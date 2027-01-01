// Which files are not worth parsing. A skipped file still becomes a file node,
// flagged `unparsed` with its reason, so status can count them and an agent
// asking "why no symbols in bundle.min.js" gets an answer instead of silence.
#ifndef ULSP_ANALYSIS_EXTRACT_SKIP_POLICY_HPP
#define ULSP_ANALYSIS_EXTRACT_SKIP_POLICY_HPP

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ulsp::analysis::extract {

enum class SkipReason : std::uint8_t { none, too_large, minified, binary };

std::string_view to_string(SkipReason reason) noexcept;

struct SkipPolicy {
    /// Larger files are not parsed: the engine does not even index them (workspace/defaults.hpp).
    std::size_t max_bytes = std::size_t{4} << 20;
    bool read_minified = false;
};

/// SkipReason::none when `bytes` should be parsed. Binary: a NUL byte in the first 8 KiB.
/// Minified: long lines, of 4 KiB and more, and next to nothing beside them, with one over 2,000
/// bytes or half of the text packed code; or that half of 16 KiB and more. A source with a picture,
/// a table or a paragraph on one line is a source.
SkipReason classify(std::string_view bytes, const SkipPolicy& policy = {});

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_SKIP_POLICY_HPP
