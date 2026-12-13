#ifndef ULSP_ANALYSIS_SRC_RESOLVE_KEYWORD_ARGS_FWD_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_KEYWORD_ARGS_FWD_HPP

#include "analysis/resolve/types.hpp"

#include <cstdint>
#include <optional>

namespace ulsp::analysis::resolve {

class Lookup;

std::optional<KeywordTarget> keyword_argument(Lookup& lookup, std::uint32_t ref);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_KEYWORD_ARGS_FWD_HPP
