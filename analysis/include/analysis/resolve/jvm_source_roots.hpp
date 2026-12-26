#ifndef ULSP_ANALYSIS_RESOLVE_JVM_SOURCE_ROOTS_HPP
#define ULSP_ANALYSIS_RESOLVE_JVM_SOURCE_ROOTS_HPP

#include "analysis/parse/language_registry.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// The platforms that the source set of a Kotlin Multiplatform file is compiled for, a bit each:
/// all for `common/src/A.kt` and `src/commonMain/kotlin/A.kt`, one for `jvm/src/A.kt`. 0: its
/// path does not say.
[[nodiscard]] std::uint32_t platforms_of(std::string_view path);

/// Whether a file sees another by their platforms: what is compiled for each of its own.
/// `jvm` sees `jvmAndPosix` and `common`, and neither of them `jvm`.
[[nodiscard]] constexpr bool sees_platforms(std::uint32_t own, std::uint32_t there) noexcept {
    return own == 0 || there == 0 || (own & ~there) == 0;
}

/// The Gradle or Maven module of a file, `core/` of `core/src/main/java/shop/Runner.java`; empty
/// for the one at the root, and where no `src/<set>/<directory>/` is in the path.
[[nodiscard]] std::string_view jvm_module(std::string_view path);

struct JvmSourceRoots {
    std::vector<std::string> dirs;
    bool all = false;
    std::uint32_t platforms = 0; // of the file they are of
    /// What is outside of them is seen where nothing inside is: a package of Scala spans the
    /// modules of a build, and which are built on which is not read.
    bool open = false;

    /// Keep the languages and source sets inside a source-set project, or the
    /// closest ancestor containing a candidate for a flat source tree. `external`: those
    /// of another project too, where one alone has any.
    template <typename Candidate, typename Path>
    void restrict(std::vector<Candidate>& candidates, Path path, bool external) const {
        if (platforms != 0) { // else it sees them all
            std::erase_if(candidates, [&](const Candidate& candidate) {
                return !sees_platforms(platforms, platforms_of(path(candidate)));
            });
        }
        if (external && !candidates.empty()) {
            const auto module = jvm_module(path(candidates.front()));
            if (candidates.size() == 1 ||
                (!module.empty() && std::ranges::all_of(candidates, [&](const auto& candidate) {
                    return jvm_module(path(candidate)) == module;
                }))) {
                return;
            }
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
        if (open && best == outside) {
            return;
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
