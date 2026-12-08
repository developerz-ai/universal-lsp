// Who depends on a name: name -> files whose last resolution consulted it,
// and import stem -> files with an import mentioning it. When a definition
// named N appears, vanishes or changes kind, only the files that consulted N
// re-resolve; a reference parked because no N existed is one of them, which
// is how parked references are retried.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_REVERSE_NAMES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_REVERSE_NAMES_HPP

#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

class ReverseNames {
public:
    /// Replaces `file`'s consulted names: `before` is what it consulted last time.
    void update(FileId file, const FlatSet<Sid>& before, const FlatSet<Sid>& after);
    void update_stems(FileId file, std::span<const std::string> before,
                      std::span<const std::string> after);

    void dependents_of_name(Sid name, FlatSet<FileId>& out) const;
    void dependents_of_stem(std::string_view stem, FlatSet<FileId>& out) const;

private:
    FlatMap<Sid, FlatSet<FileId>> names_;
    StringMap<FlatSet<FileId>> stems_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_REVERSE_NAMES_HPP
