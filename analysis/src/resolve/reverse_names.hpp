// Who depends on a name: name -> files whose last resolution consulted it,
// and import stem -> files with an import mentioning it. When a definition
// named N appears, vanishes or changes kind, only the files that consulted N
// re-resolve; a reference parked because no N existed is one of them, which
// is how parked references are retried.
//
// Of a saved workspace (Saved), whoever consulted a name comes in when the name is first asked
// for or some file consults it otherwise; from then on what is here is all there is of it.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_REVERSE_NAMES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_REVERSE_NAMES_HPP

#include "analysis/resolve/saved.hpp"
#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"
#include "short_list.hpp"

#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace ulsp::analysis::resolve {

class ReverseNames {
public:
    explicit ReverseNames(const StringPool& strings) : strings_(strings) {}

    /// Has what the files of `saved` consulted and wait for too. It outlives this.
    void attach(const Saved& saved) { saved_ = &saved; }

    /// Replaces `file`'s consulted names: `before` is what it consulted last
    /// time. Both sorted.
    void update(FileId file, std::span<const Sid> before, std::span<const Sid> after);
    void update_stems(FileId file, std::span<const std::string> before,
                      std::span<const std::string> after);

    void dependents_of_name(Sid name, FlatSet<FileId>& out);
    void dependents_of_stem(std::string_view stem, FlatSet<FileId>& out);

private:
    /// Brings in the saved files of a name or a stem, once.
    void bring_name(Sid name);
    void bring_stem(std::string_view stem);

    const StringPool& strings_;
    const Saved* saved_ = nullptr;
    FlatSet<Sid> brought_names_;
    ankerl::unordered_dense::set<std::string, XxHash, std::equal_to<>> brought_stems_;
    // Sorted file lists, not hash sets: most names are consulted by a handful
    // of files, and a set's buckets cost more than the ids (≈ 45 MB at 4.7M LOC).
    FlatMap<Sid, ShortList<FileId>> names_;
    StringMap<ShortList<FileId>> stems_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_REVERSE_NAMES_HPP
