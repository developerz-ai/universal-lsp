// What each reference of a file is proven to mean, kept where the edges of its scope do not say it.
//
// An edge is of a scope and a definition, however many references it stands for: beside a proven
// `till().open()` it covers `other().open()` in the same function as well, of which nobody knows
// anything. Where all references of a name in a scope mean the same nothing is kept, which is
// nearly everywhere.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_PROVEN_REFS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_PROVEN_REFS_HPP

#include "lookup.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

class ProvenRefs {
public:
    /// `attribute_suffix`: the plugin's, "" for none.
    ProvenRefs(Workspace& ws, const extract::FileFacts& facts, std::string_view attribute_suffix);

    /// What reference `ref` came to. Nothing is proven of one that is never added.
    void add(std::uint32_t ref, const Outcome& o);
    /// What an edge of definition `from` came to that no reference says: an implied constructor.
    void add_unsaid(std::uint32_t from, const Outcome& o);

    /// By reference: each of a name and a scope whose references do not all mean the same. Asked
    /// once, at the end.
    std::vector<ProvenRef> apart();

private:
    /// Of one reference. One of several definitions, whichever: `to` is no file, and the place of
    /// them in sets_.
    struct Meant {
        SymRef to;
        std::uint32_t before = extract::kNone; // the one of its group added before it
    };

    /// The references of one name in one scope: those that something is proven of, until apart()
    /// adds the others where it matters.
    struct Group {
        std::uint32_t last = extract::kNone;
        bool apart = false;
        /// An edge of the scope leads to a definition of the name, and none of them says it.
        bool unsaid = false;
    };

    /// An edge to a definition called `name` that the code of its scope does not call that:
    /// `start()` of `import { open as start }`.
    struct Unsaid {
        std::string_view name;
        std::uint32_t scope = extract::kNone;
        SymRef to;
    };

    std::uint64_t key(std::uint32_t ref) const;
    /// `AuditAttribute` of C#'s `[Audit]`; "" of what is no attribute.
    std::string whole_name(std::uint32_t ref) const;
    bool same(SymRef a, SymRef b) const;
    void add_to_group(std::uint32_t ref, Group& group);
    void note_unsaid(std::uint32_t scope, std::string_view written, SymRef to);
    /// Tells the groups of what no reference says.
    void join_unsaid();
    void add_rows(const Group& group, std::vector<ProvenRef>& out);

    Workspace& ws_;
    const extract::FileFacts& facts_;
    std::vector<Meant> meant_;              // by reference
    std::vector<std::vector<SymRef>> sets_; // each sorted
    FlatMap<std::uint64_t, Group> groups_;
    std::vector<Unsaid> unsaid_;
    std::string_view attribute_suffix_;
    /// What is written in two ways -> the place among the strings of the one that its groups are
    /// of, for an edge does not tell them apart: `Till` of PHP's `B\Till`, and `AuditAttribute`
    /// where the file has an `[Audit]`.
    FlatMap<std::string_view, std::uint32_t> one_name_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PROVEN_REFS_HPP
