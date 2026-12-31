// Which files resolve again when one changes: those that consulted a name it
// now answers differently, and, for a C/C++ header, every file that includes
// it however indirectly when what it changed reaches them by no name.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_INVALIDATION_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_INVALIDATION_HPP

#include "lookup.hpp"
#include "records.hpp"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

/// What a file shows every other file's resolution, to compare versions.
struct FileSurface {
    std::shared_ptr<const FactsSource> source; // null: there was no file
    std::string language;
    std::vector<PlacedEntry> entries;
    std::vector<std::string> reexports;
    std::vector<Sid> kept; // FileRecord::kept
    std::vector<ImportBinding> imports;
    std::vector<BaseEntry> bases;
    std::vector<KeywordParameter> parameters;
    std::vector<CppNameEntry> cpp_names;
    std::uint64_t include_signature = 0;
    std::vector<std::string> includes_not_here;
    /// The specs of its project-wide imports (C# `global using`), sorted.
    std::vector<std::string_view> project_usings;
    std::vector<MemberWrite> member_writes;
    std::vector<ClassBase> class_bases;
    std::vector<Sid> mixins; // the names its classes have a base under (FileRecord::mixins), sorted
    std::optional<Sid> file_class;
};

FileSurface surface_of(Workspace& ws, const FileRecord& record);

/// The files to resolve again now that `id`'s record replaced `before`, but for those of
/// dependents_of_paths().
void dependents_of_change(Workspace& ws, FileId id, const FileSurface& before,
                          FlatSet<FileId>& dirty);

/// The files to resolve again for what `id` defines, and for the members it writes, when it
/// goes.
void dependents_of_definitions(Workspace& ws, FileId id, FlatSet<FileId>& dirty);

/// The files to resolve again now that a file came to or went from each of `paths`: those
/// with an import that resolves otherwise for it, and whoever looks through one of them.
/// A stem alone says little: every file of a monorepo imports something of a `src`. All the
/// paths of a batch at once: the imports of each file that waits are resolved for it once.
void dependents_of_paths(Workspace& ws, std::span<const std::string> paths, FlatSet<FileId>& dirty);

/// Those that looked one of `bindings` up in the scope of a file, when its text went from
/// `before`, null for a new file, to `after` and its imports bind them otherwise. `handed_on`: what
/// it imports others have that do not say so, as of a `conftest.py`.
void dependents_of_bindings(Workspace& ws, const extract::FileFacts* before,
                            const extract::FileFacts& after,
                            const std::vector<ImportBinding>& bindings, bool handed_on,
                            FlatSet<FileId>& dirty);

/// Those that read a definition of `id` in whose type or bases something may be that an import
/// brings which names nothing it brings (`using X;`, `import x.*`), when `id` went from `before` to
/// `after` and such an import came or went, or trades places with another of its name.
void dependents_of_open_imports(Workspace& ws, FileId id, const FileSurface& before,
                                const FileSurface& after, FlatSet<FileId>& dirty);

/// Python: those that asked how the module `id` binds a name, or whether two modules import each
/// other by it, and find another answer now that its text went from `before`, null for a new file,
/// to `after`. What a circle came to that it closes is told by dependents_of_circles().
void dependents_of_statements(Workspace& ws, FileId id, const extract::FileFacts* before,
                              const extract::FileFacts& after, FlatSet<FileId>& dirty);

/// Those that asked whether modules import each other, of those that do now by an import that
/// Workspace::python_ran does not have, once all files of a batch are what they are.
void dependents_of_circles(Workspace& ws, FlatSet<FileId>& dirty);

/// By place in `names`, which the imports of `facts` bind: whether a lookup made for another file
/// may ask for it, which a definition here has in its type or among its bases.
std::vector<bool> seen_from_outside(const extract::FileFacts& facts,
                                    std::span<const std::string_view> names);

/// The definitions of `facts` with a module in their type: who has one of them has all that the
/// module exports, which no name is bound to (extract::kModuleType).
std::vector<std::uint32_t> module_holders(const extract::FileFacts& facts);

/// Whether the module in the type of `def`, one of the module_holders() of `facts`, is `spec`, or
/// may be.
bool hands_on_module(const extract::FileFacts& facts, std::uint32_t def, std::string_view spec);

enum class Includers : std::uint8_t {
    all,
    of_c, // whom an include that is not here concerns (includes_not_here)
};

/// Every file whose translation unit `id` is part of, `id` left out, and the
/// files an #include of its name could now reach it from.
void dependents_of_includes(Workspace& ws, FileId id, FlatSet<FileId>& dirty,
                            Includers whose = Includers::all);

/// Whoever asked whether a namespace `facts` names in a C# `global using` is in
/// scope (csharp_in_scope): those answers change when the file goes.
void dependents_of_project_usings(Workspace& ws, const extract::FileFacts& facts,
                                  FlatSet<FileId>& dirty);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_INVALIDATION_HPP
