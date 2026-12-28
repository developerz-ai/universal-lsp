// What a framework hands from one function to another (pytest's fixtures): no code calls the
// one, and a parameter of the other has the type it gives (extract::kProvidedType).
#ifndef ULSP_ANALYSIS_SRC_TYPES_PROVIDED_HPP
#define ULSP_ANALYSIS_SRC_TYPES_PROVIDED_HPP

#include "analysis/types/infer.hpp"

#include <tree_sitter/api.h>

#include <span>
#include <string_view>

namespace ulsp::analysis::types::detail {

class Provisions {
public:
    Provisions(const Provided& known, TypeStore& store, std::string_view source)
        : known_(known), store_(store), source_(source) {}

    /// A framework calls the function `name` names and hands its result on.
    bool provider(TSNode name) const;
    /// What it fills parameter `name` with, a term no code of this file made, or kNoId.
    TermId fills(TSNode name) const;
    /// What a call gives that names a provider in its `arguments`: Ruby's `create(:till)` what the
    /// factory of that name makes. kNoId for any other.
    TermId asked_for(std::span<const TSNode> arguments) const;
    /// What a provider hands on that is declared as `declared` and yields `yielded` (kNoId: it
    /// yields nothing).
    TermId handed_on(TermId declared, TermId yielded, bool annotated) const;

private:
    const Provided& known_;
    TypeStore& store_;
    std::string_view source_;
};

} // namespace ulsp::analysis::types::detail

#endif // ULSP_ANALYSIS_SRC_TYPES_PROVIDED_HPP
