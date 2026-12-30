// What the code around an object literal, or a function without written types, says its type is:
// `{ tick() {} }` returned where a `Clock` is declared, kept in a variable of that type, or given
// to a parameter of it. Its keys are that type's members, its methods implement them
// (resolve/overrides.hpp) and take what they take; no word at them says so.
#ifndef ULSP_ANALYSIS_SRC_TYPES_EXPECTED_HPP
#define ULSP_ANALYSIS_SRC_TYPES_EXPECTED_HPP

#include "analysis/types/infer.hpp"

#include <tree_sitter/api.h>

#include <cstddef>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::types::detail {

struct Binding;
class Generator;

class Expected {
public:
    explicit Expected(Generator& walk) : walk_(&walk) {}

    /// The keys of the object literal `n` are members of the type it is written for.
    void written_as(TSNode n, const NodeRule& r, int depth);
    /// What `function` is called with as its parameter `at`, by the type it or the object literal
    /// around it is written for: `ctx` of `{ run(ctx) {} }`, `run((ctx) => {})`. Else kNoId.
    TermId handed_to(TSNode function, std::size_t at, int depth);

    /// The arguments of `call`, a method of `owner` or of nothing known (kNoId), are read next.
    void enter(TSNode call, TermId owner) { calling_.emplace_back(call, owner); }

    void leave() { calling_.pop_back(); }

    /// The methods of the literals, each with the type its literal is written for.
    std::vector<Implemented>& implemented() noexcept { return implemented_; }

private:
    /// That type, or kNoId where the code around the literal, `around` others deep, says none.
    TermId written_for(TSNode literal, int depth, int around = 0);
    TermId look_around(TSNode literal, int depth, int around);
    /// What `of` has at `step` of a member path, and that without null. `call`: whose parameter
    /// the step is, `on(1)`; which signature it means the other arguments say.
    TermId as_said(TermId of, std::string_view step, TSNode at, TSNode call = {});
    TermId read(TermId of, std::string_view step, TSNode at, TSNode call = {});
    TermId present(TermId type, TSNode at);
    /// The type of what is assigned to, `app.clock` or `this.clock`, or kNoId.
    TermId held_in(TSNode place, int depth = 0);
    /// What the call takes that `n`, in the list `arguments`, is given to.
    TermId taken_by(TSNode arguments, TSNode n);
    /// The name of what the function `callee` takes as its `parameter`, `run(0)`. `bound`: that
    /// function where it is one of this file, else null.
    Sym parameter_of(TSNode callee, Binding* bound, std::ptrdiff_t parameter);

    Generator* walk_;
    std::vector<Implemented> implemented_;
    /// written_for(), and what an array literal holds: by the id of the node.
    FlatMap<const void*, TermId> written_for_, held_by_;
    /// The place of each argument, by its id, of the lists in `listed_`.
    FlatMap<const void*, std::ptrdiff_t> places_;
    FlatSet<const void*> listed_;
    std::vector<std::pair<TSNode, TermId>> calling_;
};

} // namespace ulsp::analysis::types::detail

#endif // ULSP_ANALYSIS_SRC_TYPES_EXPECTED_HPP
