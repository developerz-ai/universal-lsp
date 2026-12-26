// The functions that a framework hands on under one name, by where they are and what they are
// called: ten thousand test files each ask for the few of their own directory, and a repository
// has thousands of them.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_PROVIDED_AS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_PROVIDED_AS_HPP

#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

struct ProvidedAs {
    std::span<const SymRef> all;
    FlatMap<FileId, std::vector<SymRef>> by_file;
    /// What the functions are called themselves, whatever they are handed as.
    std::set<std::string_view> names;
    /// Of `all`, those that a plugin may hand to files which import nothing of theirs
    /// (Providers::of_plugins); empty: nobody asked yet.
    std::optional<std::vector<SymRef>> of_plugins;

    std::span<const SymRef> of(FileId file) const {
        const auto at = by_file.find(file);
        return at == by_file.end() ? std::span<const SymRef>{} : std::span(at->second);
    }

    bool contains(SymRef function) const {
        const auto there = of(function.file);
        return std::ranges::find(there, function) != there.end();
    }
};

/// By family and name.
using ProvidedNames = std::map<std::pair<Sid, Sid>, ProvidedAs>;

/// What a file consults that is handed the providers of the file at `path`, for the ones that
/// file imports: it says who asks again where its imports change.
inline std::string brought_by(std::string_view path) {
    return "?brought by " + std::string(path);
}

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PROVIDED_AS_HPP
