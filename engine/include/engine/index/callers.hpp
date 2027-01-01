// Who uses a definition. The graph's in-edges say it but for one case: `new Till(3)`
// names the class, and runs its constructor. Every answer to "what depends on this"
// (impact, affected, relations, explore, unreferenced, a trace, the LSP's call hierarchy)
// reads the edges here, so that none of them says zero where another says fifteen.
//
// And a method that overrides another: `port.step()` names the interface's, and may run the
// one asked about. Those uses are given with its own, none of them certain.
//
// Which edges are calls is analysis::graph::is_call: a construction is one. Which methods
// are constructors is their language's plugin's to say (`receivers.constructors`).
#ifndef ULSP_ENGINE_INDEX_CALLERS_HPP
#define ULSP_ENGINE_INDEX_CALLERS_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/reference_sites.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ulsp::indexer {

class OwnBlocks; // index/own_blocks.hpp

/// The type callable `row` is a member of, wherever it stands: the one its declaration is
/// in (`int Gate::run() {}`), else the one its qualified name names, in its own file
/// first (`Gate::~Gate() {}`, whose declaration is no symbol). kNoRow: none, or no telling.
analysis::index::Row member_of(const IndexSnapshot& snap, analysis::index::Row row);

/// The symbol whose name `row` has: the type, for a destructor and for a constructor
/// called what its type is; `row` itself for any other. Neither is renamed alone.
analysis::index::Row name_owner(const IndexSnapshot& snap, analysis::index::Row row);

/// Which types declare a constructor of their own, read a file at a time.
class Constructors {
public:
    /// `snap` must outlive it.
    explicit Constructors(const IndexSnapshot& snap) : snap_(snap) {}

    bool declared_by(std::uint32_t node);

private:
    const IndexSnapshot& snap_;
    std::unordered_map<std::uint32_t, std::unordered_set<analysis::index::Row>> types_; // by file
};

/// The types whose construction runs `node`: the one it is a constructor of, first, and
/// each that inherits it, a proven subclass with no constructor of its own. Empty: `node`
/// is no constructor.
std::vector<std::uint32_t> types_made_by(const IndexSnapshot& snap, std::uint32_t node);
/// The same for who asks of many: what `constructors` has read is not read again.
std::vector<std::uint32_t> types_made_by(const IndexSnapshot& snap, std::uint32_t node,
                                         Constructors& constructors);

/// Python: the attributes of the bases of its class that `node` is, where `self.x = 1` makes it in
/// a class with a base (modifier::handed): each class that assigns it has a definition, and the
/// object one attribute. The nearest of each line of bases. No edge says it, as none is a use.
std::vector<QueryEdge> attribute_above(const IndexSnapshot& snap, std::uint32_t node);

/// The other way: those of the classes built on that of `node`, a Python attribute.
std::vector<QueryEdge> attribute_below(const IndexSnapshot& snap, std::uint32_t node);

/// The definition that `node`, one of attribute_above()'s kind, sets where a base's body declares
/// it (`scheme: str`): the assignment is a use of that one and `node` has none. Else kNoIndex.
std::uint32_t declared_above(const IndexSnapshot& snap, std::uint32_t node);

/// The related methods `node` overrides or implements, including guesses, and what those
/// override, the nearest first; of an attribute attribute_above(). Empty: none in the index.
std::vector<std::uint32_t> overridden_by(const IndexSnapshot& snap, std::uint32_t node);

/// The methods that `node`, one of a class other classes are built on, may run instead of without
/// overriding them: `save` of a mixin, and of the model beside it in `class Page(Mixin, Model)`.
/// Page alone ties the two, and may be in any file: no edge says it.
struct BesideOverrides {
    std::vector<std::uint32_t> targets;
    /// A bounded or ambiguous walk returns no targets, not a prefix or proof there are none.
    bool complete = true;
};

/// More classes than this, with the method's own, are not gone through. Far past what is built on
/// one class in any repository: `Disposable` of vscode has some thousands, and a method of it that
/// is not looked for to the end can never be renamed.
inline constexpr std::size_t kMostBeside = std::size_t{1} << 16U;

BesideOverrides overridden_beside(const IndexSnapshot& snap, std::uint32_t node,
                                  std::size_t most_classes = kMostBeside);

/// What overrides or implements `node`, and what overrides that, the nearest first; of an attribute
/// attribute_below(). A change of the method is one of them all. Of a method that only runs the
/// change none is: `Sub.run` has no part in what `Base.run` calls. An edge is certain where every
/// step to it is.
std::vector<QueryEdge> overriders_of(const IndexSnapshot& snap, std::uint32_t node);

/// The edges to `node` (QueryGraph::entity_in), and for a constructor those that make an
/// instance of the types above, whichever of its overloads each of them runs. For a method
/// that overrides others the uses of those too, as guesses. One edge a user and kind, the
/// surest.
std::vector<QueryEdge> uses_of(const IndexSnapshot& snap, std::uint32_t node);

/// The same of one symbol that is several definitions (places_of, queries.hpp): one edge a user
/// and relation, the surest, and none from one of `nodes` to another. What they prove together
/// is certain (settle_together, whole_sets.hpp).
std::vector<QueryEdge> uses_of(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes);

/// What `nodes` use, those of one symbol, told the same way.
std::vector<QueryEdge> used_by(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes);

/// uses_of() for a walk over the users of users. One reference that can mean thirty
/// definitions is an edge to each: who comes by all thirty has seen its other end with the
/// first. So the uncertain edges a candidate set stands for (candidate_sets.hpp) are given
/// once, with the first node that has them, after that node's others. So are the uses of a
/// method that many override: the first of those has them.
///
/// Several walks can go together, a bit each: a set is given again to one that has not had it.
class UsesWalk {
public:
    /// `snap` must outlive it.
    explicit UsesWalk(const IndexSnapshot& snap);
    ~UsesWalk();
    UsesWalk(const UsesWalk&) = delete;
    UsesWalk& operator=(const UsesWalk&) = delete;
    UsesWalk(UsesWalk&&) = delete;
    UsesWalk& operator=(UsesWalk&&) = delete;

    /// `walks`: the bits of those that ask.
    std::vector<QueryEdge> uses_of(std::uint32_t node, std::uint64_t walks = 1);

    /// Of those the ones that a change of `node` reaches. `impl Till {}` beside `struct Till` is a
    /// part of it that its file names: who loads that file for something else has no part in Till.
    std::vector<QueryEdge> users_of(std::uint32_t node, std::uint64_t walks = 1);

private:
    /// Adds to `out` the edges of those `sets` that `walks` have not had.
    void put_back(const std::vector<std::uint32_t>& sets, std::uint64_t walks,
                  std::vector<QueryEdge>& out);

    const IndexSnapshot& snap_;
    Constructors constructors_;
    std::unique_ptr<OwnBlocks> blocks_;
    std::vector<std::uint64_t> given_;                         // by set, to which walks
    std::unordered_map<std::uint32_t, std::uint64_t> through_; // the same by overridden method
};

/// Where code makes an instance of the types above: the uses of a constructor that do not
/// spell its name. Sorted by file then offset. What reference_sites leaves out, as a
/// rename of the constructor must.
/// `read`: as of reference_sites().
std::vector<ReferenceSite> construction_sites(const IndexSnapshot& snap, std::uint32_t node,
                                              FileRefs* read = nullptr);

/// What making an instance of type `node` runs, each overload of it: a constructor of its own, or
/// of the nearest type above it that has one. Empty where that is not proven.
std::vector<analysis::index::Row> constructors_run(const IndexSnapshot& snap, std::uint32_t node);

/// Where code uses `node` by the name an import gives it: `start()` after `from till import
/// open_till as start`, through a file that hands it on too; or by the accessor another
/// language of its family has for it (accessor_uses.cpp), or an attribute's short name
/// (short_sites). Sorted by file then offset; left
/// out by reference_sites for the same reason.
/// `read`: as of those.
std::vector<ReferenceSite> alias_sites(const IndexSnapshot& snap, std::uint32_t node,
                                       FileRefs* read = nullptr);

/// Whether reference `ref` spells `target` as an accessor: `cart.getSize()` for Kotlin's
/// property `size`, `user.name` for Java's `getName()`.
bool by_accessor(const IndexSnapshot& snap, const analysis::extract::FileFacts& facts,
                 std::uint32_t ref, analysis::index::Row target);

/// Those of alias_sites that write an attribute without the end of its name: C#'s `[Audit]` for
/// `node`, an `AuditAttribute`. `as` is what stands there.
std::vector<ReferenceSite> short_sites(const IndexSnapshot& snap, std::uint32_t node);

/// Those of alias_sites, and the accessors in another language that override `node` or that
/// it overrides: each is wrong once `node` alone has another name.
std::vector<ReferenceSite> accessor_sites(const IndexSnapshot& snap, std::uint32_t node,
                                          FileRefs* read = nullptr);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_CALLERS_HPP
