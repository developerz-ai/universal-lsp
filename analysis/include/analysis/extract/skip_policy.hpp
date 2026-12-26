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
    /// Minified: some line at least this long ...
    std::size_t minified_line_bytes = 1000;
    /// ... and an average line length at least this long. Both, so one long
    /// generated table in an otherwise normal file still parses.
    std::size_t minified_average_line = 200;
};

/// SkipReason::none when `bytes` should be parsed. Binary: a NUL byte in the
/// first 8 KiB. Minified: judged on the first 64 KiB.
SkipReason classify(std::string_view bytes, const SkipPolicy& policy = {});

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_SKIP_POLICY_HPP
