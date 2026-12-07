#include "analysis/extract/skip_policy.hpp"

#include <algorithm>

namespace ulsp::analysis::extract {

SkipReason classify(std::string_view bytes, const SkipPolicy& policy) {
    if (bytes.size() > policy.max_bytes) {
        return SkipReason::too_large;
    }
    if (bytes.substr(0, 8192).find('\0') != std::string_view::npos) {
        return SkipReason::binary;
    }
    // Minification is uniform: the first 64 KiB decide, so classifying a
    // large file costs no more than a small one (and never delays a stop).
    const auto sample = bytes.substr(0, std::size_t{64} << 10);
    std::size_t lines = 0;
    std::size_t longest = 0;
    for (std::size_t start = 0; start < sample.size();) {
        const auto end = std::min(sample.find('\n', start), sample.size());
        longest = std::max(longest, end - start);
        ++lines;
        start = end + 1;
    }
    if (lines > 0 && longest >= policy.minified_line_bytes &&
        sample.size() / lines >= policy.minified_average_line) {
        return SkipReason::minified;
    }
    return SkipReason::none;
}

std::string_view to_string(SkipReason reason) noexcept {
    switch (reason) {
    case SkipReason::too_large:
        return "too-large";
    case SkipReason::minified:
        return "minified";
    case SkipReason::binary:
        return "binary";
    case SkipReason::none:
        break;
    }
    return "none";
}

} // namespace ulsp::analysis::extract
