#ifndef ULSP_ANALYSIS_RESOLVE_JVM_SOURCE_ROOTS_HPP
#define ULSP_ANALYSIS_RESOLVE_JVM_SOURCE_ROOTS_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

class FileSet;
using FileId = std::uint32_t;

struct JvmSourceRoots {
    std::vector<std::string> dirs;
    bool all = false;

    /// Keep both languages and source sets inside a source-set project, or the
    /// closest ancestor containing a candidate for a flat source tree.
    template <typename Candidate, typename Path>
    void restrict(std::vector<Candidate>& candidates, Path path, bool unique_external) const {
        if (unique_external && candidates.size() == 1) {
            return;
        }
        constexpr auto outside = std::numeric_limits<std::size_t>::max();
        const auto rank = [&](const Candidate& candidate) {
            const std::string_view name = path(candidate);
            for (std::size_t i = 0; i < dirs.size(); ++i) {
                const auto& dir = dirs[i];
                if (dir.empty() ||
                    (name.starts_with(dir) && name.substr(dir.size()).starts_with('/'))) {
                    return all ? std::size_t{0} : i;
                }
            }
            return outside;
        };
        auto best = outside;
        for (const auto& candidate : candidates) {
            best = std::min(best, rank(candidate));
        }
        std::erase_if(candidates, [&](const auto& candidate) {
            const auto at = rank(candidate);
            return at == outside || at != best;
        });
    }
};

JvmSourceRoots jvm_source_roots(FileId importer, const FileSet& files);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_JVM_SOURCE_ROOTS_HPP
