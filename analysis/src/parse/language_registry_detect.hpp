// Internal helpers shared by language_registry.cpp's claim/detect paths.
// Not part of analysis' public surface.
#ifndef ULSP_ANALYSIS_PARSE_LANGUAGE_REGISTRY_DETECT_HPP
#define ULSP_ANALYSIS_PARSE_LANGUAGE_REGISTRY_DETECT_HPP

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::parse::detect {

std::string normalize(std::string_view key);
std::vector<std::string> extensions(std::string_view base);
std::string interpreter(std::string_view head);
std::string modeline(std::string_view head);
std::size_t head_limit() noexcept;

} // namespace ulsp::analysis::parse::detect

#endif // ULSP_ANALYSIS_PARSE_LANGUAGE_REGISTRY_DETECT_HPP
