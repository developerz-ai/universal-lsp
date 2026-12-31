#include "index/seen_packages.hpp"

#include "analysis/resolve/jvm_source_roots.hpp"
#include "index/type_scopes.hpp"

#include <vector>

namespace ulsp::indexer {

InPackage seen_in_package(std::string_view from, std::string_view path, std::string_view language,
                          const analysis::parse::LanguageRegistry& languages) {
    if (directory_of(from) == directory_of(path)) {
        return InPackage::seen;
    }
    if (language != "java" && language != "kotlin" && language != "scala") {
        return InPackage::unseen;
    }
    if (analysis::resolve::other_module(from, path)) {
        return InPackage::elsewhere;
    }
    const auto roots = analysis::resolve::jvm_source_roots(from, language, languages);
    std::vector<std::string_view> left{path};
    roots.restrict(left, [](std::string_view each) { return each; }, false);
    if (left.empty()) {
        return InPackage::unseen;
    }
    return roots.all ? InPackage::seen : InPackage::nearest;
}

} // namespace ulsp::indexer
