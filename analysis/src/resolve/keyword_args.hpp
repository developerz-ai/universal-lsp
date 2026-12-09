// Keyword-argument resolution: `f(name=value)` reads a parameter of the
// callee, not a local binding of the caller. Kept separate from the bare-name
// lookup chain in lookup.cpp so each file has one job.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_KEYWORD_ARGS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_KEYWORD_ARGS_HPP

#include "keyword_args_fwd.hpp"
#include "lookup.hpp"

namespace ulsp::analysis::resolve {

/// The parameter `text` of the syntactically owning call of reference `ref`,
/// or an empty outcome when `ref` is not a keyword argument (or cannot be
/// tied to a callee with that parameter).
std::optional<Outcome> keyword_argument(Lookup& lookup, std::uint32_t ref, std::string_view text);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_KEYWORD_ARGS_HPP
