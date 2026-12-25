#ifndef ULSP_ANALYSIS_RESOLVE_JVM_SOURCE_ROOTS_HPP
#define ULSP_ANALYSIS_RESOLVE_JVM_SOURCE_ROOTS_HPP

#include "analysis/parse/language_registry.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

struct JvmSourceRoots {
    std::vector<std::string> dirs;
    bool all = false;

    /// Keep the languages and source sets inside a source-set project, or the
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

/// `language` is that of the file `importer`: the languages of its family have a directory
/// each in a source set.
[[nodiscard]] JvmSourceRoots jvm_source_roots(std::string_view importer, std::string_view language,
                                              const parse::LanguageRegistry& languages);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_JVM_SOURCE_ROOTS_HPP
