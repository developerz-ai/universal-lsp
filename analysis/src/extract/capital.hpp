// Whether a name begins with a capital, of any script: what Go exports, `Éclair` too.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CAPITAL_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CAPITAL_HPP

#include <string_view>

namespace ulsp::analysis::extract::detail {

/// By Unicode 15.0, as Go goes by from 1.21 on. False for "", and for bytes that are no UTF-8.
bool begins_with_capital(std::string_view name) noexcept;

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CAPITAL_HPP
