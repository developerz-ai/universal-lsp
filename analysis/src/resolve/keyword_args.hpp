// Python parameters in resolution: a keyword label `f(name=value)` names a
// parameter of the callee, not a local binding of the caller; a read of a
// parameter is local (Lookup::parameter_bound). Kept apart from the bare-name
// lookup chain in lookup.cpp so each file has one job.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_KEYWORD_ARGS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_KEYWORD_ARGS_HPP

#include "keyword_args_fwd.hpp"
#include "lookup.hpp"

namespace ulsp::analysis::resolve {

/// The parameter keyword label `ref` binds: its owning call resolves, with
/// proof, to exactly one callee that declares a keyword-eligible parameter of
/// that name. nullopt otherwise, or when `ref` is no keyword label.
std::optional<KeywordTarget> keyword_argument(Lookup& lookup, std::uint32_t ref);

/// The keyword labels of `file` name no parameter from now on: it is resolved again, or gone. No
/// file whose parameters they named has it among its readers (Workspace::labelled) any more.
void forget_labels(Workspace& ws, FileId file);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_KEYWORD_ARGS_HPP
