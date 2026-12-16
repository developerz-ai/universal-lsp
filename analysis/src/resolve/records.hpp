// A file's record in the resolver's workspace, and the views of it that
// decide what an edit invalidates: its definition entries and the names its
// imports bind.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_RECORDS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_RECORDS_HPP

#include "lookup.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

const extract::ExtractionRules& rules_of(std::string_view lang);

// What a file's definitions look like to every other file's resolution:
// their Tier 3 type too, which a typed receiver elsewhere may have read,
// whether their file is a script, and what a C++ function takes.
using Entry = std::tuple<Sid, Sid, extract::DefKind, Sid, bool, bool, std::string_view,
                         extract::Visibility, bool, std::uint64_t>;

std::vector<Entry> entries(const FileRecord& r);

/// Rust: an item of an `impl` or a trait. No bare name and no module path
/// reaches it, only its type's (`Self::Error`, `Line::new`).
bool rust_associated(const FileRecord& r, std::uint32_t def);

FileRecord build_record(Workspace& ws, std::shared_ptr<const FactsSource> facts,
                        std::string_view path);

/// The names import `i` binds.
std::vector<std::string_view> bound_names(const extract::FileFacts& facts, std::uint32_t i);

/// Class name, base name, qualified class name, base qualifier, declared order.
using BaseEntry = std::tuple<std::string, std::string, std::string, std::string, std::uint32_t>;
std::vector<BaseEntry> inheritance(const extract::FileFacts& facts);

/// Owner's qualified name, parameter name and its FileFacts::params row: a
/// keyword label stores the row, so a moved row re-resolves it too.
using KeywordParameter = std::tuple<std::string, std::string, std::uint32_t>;

/// Each parameter a keyword label can bind, sorted: a change re-resolves the
/// labels that named it.
std::vector<KeywordParameter> keyword_parameters(const extract::FileFacts& facts);

/// (bound name, spec) for each name a file's imports bind, sorted.
std::vector<std::pair<std::string, std::string>> import_bindings(const extract::FileFacts& facts);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RECORDS_HPP
