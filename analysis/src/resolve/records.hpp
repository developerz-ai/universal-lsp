// A file's record in the resolver's workspace, and the views of it that
// decide what an edit invalidates: its definition entries and the names its
// imports bind.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_RECORDS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_RECORDS_HPP

#include "lookup.hpp"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

/// The order a file's edges are kept in.
inline constexpr auto edge_order = [](const ResolvedEdge& e) {
    return std::tuple{e.from_def, e.to.file, e.to.def, e.kind, e.provenance, e.candidates};
};

/// The extraction rules of `lang` in the workspace's languages; none for a
/// language it does not have.
const extract::ExtractionRules& rules_of(const Workspace& ws, std::string_view lang);

// What a file's definitions look like to every other file's resolution:
// their Tier 3 type too, which a typed receiver elsewhere may have read,
// whether their file is a script, what a C++ function takes, what a Go interface asks for
// or whether a tag names a C
// type, the receiver an extension is called on (whether it is one, and the name that
// spells it), its place among the definitions of its name and kind (an edge finds it by
// that: two of one name may trade theirs), and the kind and visibility of every
// definition around it (who sees a member of a class nobody sees).
using Entry = std::tuple<Sid, Sid, extract::DefKind, Sid, std::uint32_t, bool, std::string_view,
                         extract::Visibility, bool, std::uint64_t, bool, std::string_view,
                         std::uint32_t, std::uint64_t>;

/// The place in one of what says its file is a script.
inline constexpr std::size_t kScript = 8;

/// An entry, and the definition of the file it is of.
struct PlacedEntry {
    Entry entry;
    std::uint32_t def = extract::kNone;
};

/// By entry.
std::vector<PlacedEntry> entries(const FileRecord& r);

/// Python: whether member `def` is an attribute that a method assigns, `self.side = 1`, and that
/// the body of its class does not declare. `method`: the last one of the class before it, or kNone.
inline bool assigned_in(const extract::Defs& defs, std::uint32_t method, std::uint32_t def) {
    return method != extract::kNone &&
           defs.name_range[def].bytes.begin < defs.range[method].bytes.end;
}

/// The name by which a file with tests asks for what every test is handed (TestKind::everywhere).
inline constexpr std::string_view kEverywhere = "?everywhere";

/// Rust: an item of an `impl` or a trait. No bare name and no module path
/// reaches it, only its type's (`Self::Error`, `Line::new`).
bool rust_associated(const FileRecord& r, std::uint32_t def);

/// Rust: `mod name;`, whose items are in a file of their own. A `mod name { ... }`
/// has them inline, and a file where its would be is a stray one. A head on lines
/// of its own (`mod a\n;`) reads as inline: such a module finds no file, never a
/// wrong one.
bool rust_out_of_line(const FileRecord& r, std::uint32_t def);

/// Gives `ws` the autoload rules of the first file whose language has some.
void learn_autoload(Workspace& ws, std::string_view language);

FileRecord build_record(Workspace& ws, std::shared_ptr<const FactsSource> facts,
                        std::string_view path);

/// The names import `i` binds.
std::vector<std::string_view> bound_names(const extract::FileFacts& facts, std::uint32_t i);

/// What Python's `from m import f as g, h` takes from `m`, as `m` calls it: any of
/// them can be a file. `*` too; nothing of `import m as n`.
std::vector<std::string_view> python_members(const extract::FileFacts& facts, std::uint32_t i);

/// Import `i` is part of what the file exports: a re-export, and in Python whatever a
/// `from a import b` at its top binds, which `from here import b` takes.
bool exports_import(const extract::FileFacts& facts, std::uint32_t i);

/// Such an import exports every name of its module (`export * from`, `from a import *`).
bool exports_all(const extract::FileFacts& facts, std::uint32_t i);

/// ECMAScript: takes from `exports`, by name, those that an import of the name does not mean. Where
/// the module has `exports.open = ..` it is that one; beside an exported `open` it is none of
/// `kit.open = ..`, which it may be beside one that nothing exports (`module.exports = kit`).
void drop_given_elsewhere(const extract::FileFacts& facts,
                          std::vector<std::pair<Sid, std::uint32_t>>& exports);

/// ECMAScript: the names of definitions that no word and no clause exports, while the module hands
/// on what others have by that name, or may: `export * from './a'` beside `function open()`. An
/// import takes that one. Sorted; `r` has all else that build_record() gives it.
std::vector<Sid> kept_inside(StringPool& strings, const FileRecord& r);

inline constexpr std::string_view kDefaultExport = "default";

/// What the module calls the name import `i` of `r` binds as `bound`; empty when it is the
/// module itself, or not told. kDefaultExport for its default, whatever that is named, and
/// extract::kWholeModule where the statement says that it is the module.
std::string_view exported_name(const FileRecord& r, std::uint32_t i, Sid bound);

/// Whether import `i` takes, under the name that its module calls `exported`, the default of it:
/// `import d from`, `import { default as d } from`.
bool takes_default(const extract::FileFacts& facts, std::uint32_t i, std::string_view exported);

/// ES modules: the constant that has the name of interface or alias `def`, where both are declared
/// (`interface Kit {}`, `const Kit = { run() {} }`). It is what the name means as a value.
std::optional<std::uint32_t> constant_beside(const FileRecord& r, std::uint32_t def);

/// ES modules: the interface or alias that says what constant `def` makes, where both are declared:
/// `interface Row {}` beside `const Row: { new (): Row }`, by convention: no fact has the `new`.
/// Nothing where the constant's type is not written or is a plain one, `const Row: number`: what
/// the class of `const Row = mixin(Base)` makes may be another type.
std::optional<std::uint32_t> made_by(const FileRecord& r, std::uint32_t def);

/// The import that place `at` of Imports::bound_names is of.
std::uint32_t import_of(const extract::Imports& imports, std::uint32_t at);

using extract::definition_at;

/// Class name, base name, qualified class name, base qualifier, declared order,
/// whether the class may not have it (Ruby `include M if x`), and how it has it
/// (Refs::mixin).
using BaseEntry = std::tuple<std::string, std::string, std::string, std::string, std::uint32_t,
                             bool, std::uint8_t, std::string>;
std::vector<BaseEntry> inheritance(const extract::FileFacts& facts);

/// The last name of what Ruby's base `row` is of (FileRecord::mixed_into); empty where nothing
/// says it.
std::string_view ruby_holder(const extract::FileFacts& facts, std::uint32_t row);

/// Owner's qualified name, parameter name and its FileFacts::params row: a
/// keyword label stores the row, so a moved row re-resolves it too.
using KeywordParameter = std::tuple<std::string, std::string, std::uint32_t>;

/// Each parameter a keyword label can bind, sorted: a change re-resolves the
/// labels that named it.
std::vector<KeywordParameter> keyword_parameters(const extract::FileFacts& facts);

/// Bound name, spec, what else decides what it means: the name there, whether the
/// whole file sees it, and how many imports above bind the name too, of which one is meant.
using ImportBinding = std::tuple<std::string, std::string, std::string, bool, std::uint32_t>;

/// One for each name a file's imports bind, sorted.
std::vector<ImportBinding> import_bindings(const extract::FileFacts& facts);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RECORDS_HPP
