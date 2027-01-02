// What Go writes of types that no row of its plugin describes: those that are put together,
// `chan Event`, `map[string]Pod`, `struct{ pod Pod }`, and the names that are given a type or a
// value in a way of their own: `case event := <-ch:`, `case *Pod:`, `(pod *Pod, err error)`.
#ifndef ULSP_ANALYSIS_SRC_TYPES_GO_TYPES_HPP
#define ULSP_ANALYSIS_SRC_TYPES_GO_TYPES_HPP

#include "analysis/types/term.hpp"

#include <tree_sitter/api.h>

#include <span>

namespace ulsp::analysis::types {

struct NodeRule;

namespace detail {

class Generator;

/// Asked of any language; of another than Go it does nothing and says so.
class GoTypes {
public:
    explicit GoTypes(Generator& walk) : walk_(walk) {}

    /// The type that `n`, a node without a row, writes.
    TermId read(TSNode n, int depth);
    /// What `n`, `<-ch`, gives.
    TermId received(TSNode n, int depth);
    /// `make(chan Event)`, and `Case(pod)` of a `type Case = api.Pod`; kNoId for any other call.
    TermId made(TSNode callee, std::span<const TSNode> arguments, int depth);
    /// The type that `name` of `name{..}` is an alias of, or kNoId.
    TermId alias(TSNode name, int depth);

    /// `n` is `event, ok := <-ch` of a `select` or `_, pod := range pods`, and is read.
    bool gives(TSNode n, int depth);
    /// The case `n`, whose scope is open, has an `x` of its own in `switch x := x.(type)`: a `Pod`
    /// in `case *Pod:`. Of several types, or of `nil`, it is what was switched over: not told.
    void narrows(TSNode n, int depth);
    /// The names in `list`, what a function gives: of its body, as its parameters are.
    void results(TSNode list, int depth);
    /// `a, b *Pod`: each field of `n` that stands behind the first, whose slot `first` is.
    void beside(TSNode n, const NodeRule& r, Sym klass, TermId first);

private:
    bool go() const;

    Generator& walk_;
};

} // namespace detail
} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_SRC_TYPES_GO_TYPES_HPP
