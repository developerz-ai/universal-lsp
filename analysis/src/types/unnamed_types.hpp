// The types that no name says. TypeScript's: one written in place, `{ scene: Scene }`, a member of
// another, `App["scene"]`, what a function returns, `ReturnType<typeof make>`, and several at
// once, `A & { at: Date }` (intersections.cpp). Python's `"Till | None"`. C's `struct { int n; }`
// and Go's `struct{ n int }`.
#ifndef ULSP_ANALYSIS_SRC_TYPES_UNNAMED_TYPES_HPP
#define ULSP_ANALYSIS_SRC_TYPES_UNNAMED_TYPES_HPP

#include "analysis/parse/quoted_types.hpp"
#include "analysis/support/strings.hpp"
#include "analysis/types/term.hpp"

#include <tree_sitter/api.h>

#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::types {

struct NodeRule;

namespace detail {

class Generator;

class UnnamedTypes {
public:
    explicit UnnamedTypes(Generator& walk) : walk_(&walk) {}

    /// The type `n`, a node that no row of the plugin describes.
    TermId read(TSNode n, int depth);
    /// `ReturnType<typeof make>`, `InstanceType<typeof App>`: the type that `name` works out of
    /// what `arguments` holds; kNoId for any other name.
    TermId worked_out(std::string_view name, TSNode arguments, int depth);
    /// Python's `string`, read as it would be without its quotes; unknown for one that is no type.
    TermId quoted(TSNode string, int depth);
    /// C: `n` is a struct or a union that is written out and has no tag.
    bool untagged(TSNode n) const;
    /// C: the type of `struct { int n; } at;`, a class that its place names; unknown for one that
    /// is not written out.
    TermId struct_in_place(TSNode n, int depth);
    /// The class of the `members` written in `n`, which stands for it, each time it is read.
    TermId of_members(TSNode n, std::span<const TSNode> members, int depth);
    /// The alias `n` of a type that has a name or a shape of its own: what is written in place in
    /// it has members with types, whoever reads them.
    void of_alias(TSNode n, const NodeRule& r, int depth);
    /// What stands in the body `body` of `sym`; the parts of `A & B` that have a name become
    /// bases of it.
    std::vector<TSNode> own_members_of(TSNode body, Sym sym, int depth);

private:
    /// `{ scene: Scene }`: a class without a name, one for each place where one is written.
    TermId in_place(TSNode n, int depth);
    /// The class of the `members` written in `n`, which stands for it (extract::kInPlace).
    TermId class_at(TSNode n, std::span<const TSNode> members, int depth);
    /// `(props: { scene: Scene }) => void`: what is written in place in it has members with types.
    void of_function(TSNode n, int depth);
    /// `App["scene"]`, `Rows[number]`.
    TermId member_of(TSNode n, int depth);

    Generator* walk_;
    std::optional<parse::QuotedTypes> quoted_; // once there is one
    FlatMap<const void*, TermId> in_place_;    // by the id of the node
};

} // namespace detail
} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_SRC_TYPES_UNNAMED_TYPES_HPP
