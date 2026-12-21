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

/// The extraction rules of `lang` in the workspace's languages; none for a
/// language it does not have.
const extract::ExtractionRules& rules_of(const Workspace& ws, std::string_view lang);

// What a file's definitions look like to every other file's resolution:
// their Tier 3 type too, which a typed receiver elsewhere may have read,
// whether their file is a script, what a C++ function takes, and the receiver an
// extension is called on (whether it is one, and the name that spells it).
using Entry = std::tuple<Sid, Sid, extract::DefKind, Sid, bool, bool, std::string_view,
                         extract::Visibility, bool, std::uint64_t, bool, std::string_view>;

std::vector<Entry> entries(const FileRecord& r);

/// Rust: an item of an `impl` or a trait. No bare name and no module path
/// reaches it, only its type's (`Self::Error`, `Line::new`).
bool rust_associated(const FileRecord& r, std::uint32_t def);

/// Rust: `mod name;`, whose items are in a file of their own. A `mod name { ... }`
/// has them inline, and a file where its would be is a stray one. A head on lines
/// of its own (`mod a\n;`) reads as inline: such a module finds no file, never a
/// wrong one.
bool rust_out_of_line(const FileRecord& r, std::uint32_t def);

/// FileRecord::macro_blocks of a Rust file's facts. Read again whenever the facts
/// are, a save that only moved the text included: the spans are where it is now.
std::vector<FileRecord::MacroBlock> rust_macro_blocks(StringPool& strings,
                                                      const extract::FileFacts& facts);

FileRecord build_record(Workspace& ws, std::shared_ptr<const FactsSource> facts,
                        std::string_view path);

/// The names import `i` binds.
std::vector<std::string_view> bound_names(const extract::FileFacts& facts, std::uint32_t i);

/// What Python's `from m import f as g, h` takes from `m`, as `m` calls it: any of
/// them can be a file. `*` too; nothing of `import m as n`.
std::vector<std::string_view> python_members(const extract::FileFacts& facts, std::uint32_t i);

inline constexpr std::string_view kDefaultExport = "default";

/// What the module calls the name import `i` binds as `bound`; empty when it is the
/// module itself, or not told. kDefaultExport for its default, whatever that is named.
std::string_view exported_name(const extract::FileFacts& facts, std::uint32_t i,
                               std::string_view bound);

/// The innermost definition around byte `at`, or kNone.
std::uint32_t definition_at(const extract::FileFacts& facts, std::uint32_t at);

/// Class name, base name, qualified class name, base qualifier, declared order,
/// and whether the class may not have it (Ruby `include M if x`).
using BaseEntry =
    std::tuple<std::string, std::string, std::string, std::string, std::uint32_t, bool>;
std::vector<BaseEntry> inheritance(const extract::FileFacts& facts);

/// Owner's qualified name, parameter name and its FileFacts::params row: a
/// keyword label stores the row, so a moved row re-resolves it too.
using KeywordParameter = std::tuple<std::string, std::string, std::uint32_t>;

/// Each parameter a keyword label can bind, sorted: a change re-resolves the
/// labels that named it.
std::vector<KeywordParameter> keyword_parameters(const extract::FileFacts& facts);

/// Bound name, spec, what else decides what it means: the name there, whether the
/// whole file sees it.
using ImportBinding = std::tuple<std::string, std::string, std::string, bool>;

/// One for each name a file's imports bind, sorted.
std::vector<ImportBinding> import_bindings(const extract::FileFacts& facts);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RECORDS_HPP
