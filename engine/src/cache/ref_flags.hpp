// How a stored reference packs its context and receiver typing (facts_codec.cpp).
#ifndef ULSP_ENGINE_SRC_CACHE_REF_FLAGS_HPP
#define ULSP_ENGINE_SRC_CACHE_REF_FLAGS_HPP

#include "analysis/extract/file_facts.hpp"
#include "engine/cache/column_codec.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ulsp::cache::detail {

// A reference's context, receiver typing and path flag share one byte:
// bits 0-3 the RefContext, 4-5 the TypeVia, 6 receiver_is_path, 7 guarded.
inline constexpr unsigned via_shift = 4;
inline constexpr unsigned path_bit = 6;
inline constexpr unsigned guarded_bit = 7;
inline constexpr auto last_context =
    static_cast<unsigned>(analysis::extract::RefContext::association);
static_assert(last_context < (1U << via_shift),
              "a new RefContext needs a wider field in the reference flags");
static_assert(static_cast<unsigned>(analysis::extract::TypeVia::member_path) < 4U,
              "a new TypeVia needs a wider field in the reference flags");

inline std::vector<std::uint8_t> ref_flags(const analysis::extract::Refs& r) {
    std::vector<std::uint8_t> out(r.size());
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<std::uint8_t>(static_cast<unsigned>(r.context[i]) |
                                           (static_cast<unsigned>(r.receiver_via[i]) << via_shift) |
                                           (r.receiver_is_path[i] != 0 ? 1U << path_bit : 0U) |
                                           (r.guarded[i] != 0 ? 1U << guarded_bit : 0U));
    }
    return out;
}

inline void split_ref_flags(ByteReader& in, analysis::extract::Refs& r) {
    const auto flags = columns::get_column<std::uint8_t>(in);
    r.context.resize(flags.size());
    r.receiver_via.resize(flags.size());
    r.receiver_is_path.resize(flags.size());
    r.guarded.resize(flags.size());
    for (std::size_t i = 0; i < flags.size(); ++i) {
        const unsigned f = flags[i];
        const unsigned context = f & ((1U << via_shift) - 1U);
        const unsigned via = (f >> via_shift) & 3U;
        if (context > last_context ||
            via > static_cast<unsigned>(analysis::extract::TypeVia::member_path)) {
            in.fail("reference flags " + std::to_string(f) + " hold no RefContext or no TypeVia");
        }
        r.context[i] = static_cast<analysis::extract::RefContext>(context);
        r.receiver_via[i] = static_cast<analysis::extract::TypeVia>(via);
        r.receiver_is_path[i] = static_cast<std::uint8_t>((f >> path_bit) & 1U);
        r.guarded[i] = static_cast<std::uint8_t>((f >> guarded_bit) & 1U);
    }
}

} // namespace ulsp::cache::detail

#endif // ULSP_ENGINE_SRC_CACHE_REF_FLAGS_HPP
