#ifndef ULSP_ANALYSIS_SRC_RESOLVE_KEYWORD_ARGS_FWD_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_KEYWORD_ARGS_FWD_HPP

#include <cstdint>
#include <optional>
#include <string_view>

namespace ulsp::analysis::resolve {

struct Outcome;
class Lookup;

std::optional<Outcome> keyword_argument(Lookup& lookup, std::uint32_t ref, std::string_view text);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_KEYWORD_ARGS_FWD_HPP
