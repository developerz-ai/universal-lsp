#include "packed_edges.hpp"

#include "analysis/support/bytes.hpp"

#include <cstdint>

namespace ulsp::analysis::resolve {
namespace {

/// A step from `before` to `now`, either way, small steps as small numbers.
std::uint64_t step(std::uint32_t before, std::uint32_t now) {
    const auto by = static_cast<std::int64_t>(now) - static_cast<std::int64_t>(before);
    return (static_cast<std::uint64_t>(by) << 1U) ^ static_cast<std::uint64_t>(by >> 63U);
}

std::uint32_t after(std::uint32_t before, std::uint64_t step) {
    const auto by = (step >> 1U) ^ (~(step & 1U) + 1U);
    return static_cast<std::uint32_t>(before + by);
}

/// A step and, in its low bit, whether what is not a place is as it was in the edge before.
constexpr unsigned same_bit = 1;

} // namespace

PackedEdges::PackedEdges(std::span<const ResolvedEdge> edges) {
    if (edges.empty()) {
        return;
    }
    BytesOut out;
    out.varint(edges.size());
    ResolvedEdge last{.from_def = 0, .to = {}};
    for (const ResolvedEdge& e : edges) {
        const bool same = e.kind == last.kind && e.provenance == last.provenance &&
                          e.candidates == last.candidates;
        out.varint(step(last.from_def, e.from_def) << same_bit | (same ? 1U : 0U));
        out.varint(step(last.to.file, e.to.file));
        out.varint(step(last.to.def, e.to.def));
        if (!same) {
            out.pod(e.kind);
            out.pod(e.provenance);
            out.varint(e.candidates);
        }
        last = e;
    }
    bytes_ = out.take();
    bytes_.shrink_to_fit();
}

std::vector<ResolvedEdge> PackedEdges::edges() const {
    std::vector<ResolvedEdge> out;
    if (bytes_.empty()) {
        return out;
    }
    BytesIn in(bytes_, "resolve::PackedEdges");
    out.resize(in.count(3));
    ResolvedEdge last{.from_def = 0, .to = {}};
    for (ResolvedEdge& e : out) {
        const auto from = in.varint();
        last.from_def = after(last.from_def, from >> same_bit);
        last.to.file = after(last.to.file, in.varint());
        last.to.def = after(last.to.def, in.varint());
        if ((from & 1U) == 0) {
            last.kind = in.pod<graph::EdgeKind>();
            last.provenance = in.pod<graph::Provenance>();
            last.candidates = static_cast<std::uint16_t>(in.varint());
        }
        e = last;
    }
    in.expect_done();
    return out;
}

} // namespace ulsp::analysis::resolve
