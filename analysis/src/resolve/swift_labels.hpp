// Swift's labels are part of a method's name: which methods of one name a call can mean, by what it
// writes before its arguments and how many it gives. Their types are not compared.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_SWIFT_LABELS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_SWIFT_LABELS_HPP

#include "file_record.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::resolve {

/// What call `ref` writes, as CppFacts::argument_type has it; empty where that is not told, and in
/// the other languages.
std::string_view swift_labels_of(const extract::FileFacts& facts, std::uint32_t ref);

/// Whether a call that writes `labels` may be one of `def`. Yes where either is not told.
bool labels_fit(const FileRecord& there, std::uint32_t def, std::string_view labels);

/// Whether some call fits both: `open("x")` is one of `open(_ n: Int)` and of
/// `open(_ s: String, twice: Bool = false)`.
bool one_call_fits(const FileRecord& a, std::uint32_t own, const FileRecord& b,
                   std::uint32_t other);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_SWIFT_LABELS_HPP
