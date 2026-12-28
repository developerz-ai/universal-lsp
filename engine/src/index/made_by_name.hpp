// Whether everybody who has an instance of a type wrote its name to get it, for the walk to the
// tests that a change can break (index/affected_walk.hpp).
//
// `x.call` may run the `call` of any class, and in a dynamic language each such place is a guess at
// every one of them. But what runs `Files#call` has a `Files`, and somebody on the way to it wrote
// `Files.new`. So the tests that can run it are among those that reach the name of the class, and
// the walk follows that name anyway: the guesses add nothing but tests that cannot.
//
// It holds of a class that stands alone. Any other may be handed out by who never names it:
//   - one with a base, or that is one: a registry has the subclasses of its class (`inherited`,
//     `__subclasses__`), a setting names one of them, a factory answers with the base;
//   - one with a decorator or an annotation, which gives it to a framework;
//   - in a language that opens classes again, one without a constructor of its own: `class String`
//     of a project is Ruby's, and a literal makes one. Nobody opens it to say how it is made.
// A method that overrides one is run by who has the other, and what implements an interface may not
// say so (Go, TypeScript).
#ifndef ULSP_ENGINE_SRC_INDEX_MADE_BY_NAME_HPP
#define ULSP_ENGINE_SRC_INDEX_MADE_BY_NAME_HPP

#include "engine/index/callers.hpp"
#include "engine/index/index_snapshot.hpp"
#include "index/program_starts.hpp"
#include "index/same_name.hpp"

#include <cstdint>
#include <map>
#include <unordered_set>

namespace ulsp::indexer {

class MadeByName {
public:
    using Row = analysis::index::Row;

    /// All three have to outlive it.
    MadeByName(const IndexSnapshot& snap, ProgramStarts& starts, SameNames& names)
        : snap_(snap), starts_(starts), names_(names), constructors_(snap) {}

    /// Of a type or a module, wherever it is opened again.
    bool holds(Row type);

    /// Of the owner of `node`, a member of type `owner`, as far as that says who runs `node`.
    bool of_member(std::uint32_t node, Row owner);

private:
    bool stands_alone(std::uint32_t part);
    bool names_a_base(Row type);

    const IndexSnapshot& snap_;
    ProgramStarts& starts_;
    SameNames& names_;
    Constructors constructors_;
    std::map<Row, bool> known_;
    /// By file asked of: its definitions that name a base.
    std::map<std::uint32_t, std::unordered_set<std::uint32_t>> built_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_MADE_BY_NAME_HPP
