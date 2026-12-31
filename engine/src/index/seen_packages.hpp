// Whether one file of a package sees what another one of it has by its bare name. In Go and C# that
// is a file beside it. A package of the JVM spans the source roots of a program: `src/main/java/a`
// and `src/test/java/a`, or `src/a` and `test/a`, are one.
#ifndef ULSP_ENGINE_SRC_INDEX_SEEN_PACKAGES_HPP
#define ULSP_ENGINE_SRC_INDEX_SEEN_PACKAGES_HPP

#include "analysis/parse/language_registry.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::indexer {

enum class InPackage : std::uint8_t {
    unseen,    // it is not compiled with that one, as main is not with the tests
    elsewhere, // of another module, which nobody says it is built on
    nearest,   // no layout says; the resolver takes it where no nearer directory has the name
    seen,
};

/// Whether code in `from`, a file of `language`, sees what is in `path`, which has its package.
InPackage seen_in_package(std::string_view from, std::string_view path, std::string_view language,
                          const analysis::parse::LanguageRegistry& languages);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SEEN_PACKAGES_HPP
