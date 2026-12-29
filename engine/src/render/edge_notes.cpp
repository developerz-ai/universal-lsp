// What an answer says of an edge beside its two ends: how sure it is, and on which lines it stands.
#include "engine/render/answers.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace ulsp::render {

bool by_whole_set(const indexer::QueryEdge& e) {
    return e.candidates != 0 && !analysis::graph::is_candidate(e.kind);
}

std::string whole_set(std::size_t candidates) {
    return candidates == 0 ? "" : " (any of its " + std::to_string(candidates) + ")";
}

std::string provenance(const indexer::QueryEdge& edge) {
    using analysis::graph::Provenance;
    if (by_whole_set(edge)) {
        return whole_set(edge.candidates);
    }
    if (edge.candidates != 0 || analysis::graph::is_candidate(edge.kind)) {
        return " (candidate" +
               (edge.candidates != 0 ? " 1 of " + std::to_string(edge.candidates) : "") + ")";
    }
    return edge.provenance == Provenance::resolved
               ? ""
               : " (" + std::string(analysis::graph::to_string(edge.provenance)) + ")";
}

std::string whole_set_note(const indexer::Impact& impact) {
    const bool any = std::ranges::any_of(
        impact.items, [](const indexer::ImpactItem& item) { return item.whole_set != 0; });
    return any ? "any of its N: the use can mean N definitions, and each of them is changed or "
                 "depends on the change, so it is proven whichever it means\n"
               : "";
}

namespace {

/// `at lines 9, 14`; "" for none.
std::string at_lines(const std::vector<std::uint32_t>& lines) {
    constexpr std::size_t shown = 5;
    if (lines.empty()) {
        return {};
    }
    std::string out = lines.size() == 1 ? "at line " : "at lines ";
    for (std::size_t i = 0; i < std::min(lines.size(), shown); ++i) {
        out += (i == 0 ? "" : ", ") + std::to_string(lines[i]);
    }
    return out +
           (lines.size() > shown ? ", +" + std::to_string(lines.size() - shown) + " more" : "");
}

} // namespace

std::string use_lines(const indexer::UseLines& use, bool of_the_subject) {
    auto out = at_lines(use.lines);
    if (const auto open = at_lines(use.open); !open.empty()) {
        out += (out.empty() ? "" : "; ") + ("uncertain " + open);
    }
    return out.empty() ? out : "  " + out + (of_the_subject ? " of the subject" : "");
}

} // namespace ulsp::render
