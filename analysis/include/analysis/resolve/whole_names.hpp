// Which definition an import says by its whole name, its package or namespace first.
#ifndef ULSP_ANALYSIS_RESOLVE_WHOLE_NAMES_HPP
#define ULSP_ANALYSIS_RESOLVE_WHOLE_NAMES_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::resolve {

/// Whether `spec`, as an import statement writes it (`com.shop.Till`, `static com.shop.Till.open`,
/// `App\Till`, `Shop.Till`), is definition `def` of the file those facts are of.
bool declares_import(const extract::FileFacts& facts, std::uint32_t def, std::string_view spec);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_WHOLE_NAMES_HPP
