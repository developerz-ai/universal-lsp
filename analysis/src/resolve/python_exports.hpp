// What the names at the top of Python modules mean to the resolver (python_bound.hpp).
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_EXPORTS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_EXPORTS_HPP

#include "analysis/extract/python_names.hpp"
#include "workspace.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// extract::TopNames::of() the name `sid`, from the indexes of `r`.
std::vector<extract::TopBinding> top_bindings(const FileRecord& r, Sid sid);

/// Whether the module gives the name a value that no definition stands for (extract::kGivenValue).
bool given_a_value(const FileRecord& r, Sid sid);

/// So many statements of the module bind the name that none of them is an answer: nobody goes
/// through them all for each use.
bool crowded(const FileRecord& r, Sid sid);

/// Whether definitions of the file `file` bind the name there, of one sort, and nothing else does:
/// the file's own lookup says then all there is to it. Not of a crowded() one.
bool only_defined(Workspace& ws, FileId file, Sid sid);

/// Whether the module `file` has another by the name once it is read further.
bool bound_again(Workspace& ws, FileId file, Sid sid);

/// The file of the package that `file` is the `__init__.py` of that is called `name`.
bool names_a_file(Workspace& ws, FileId file, Sid sid);

/// What who asks the Python module at `path` consults, beside the name (PythonModules::On), and a
/// change of that says: where its imports lead, which files it runs, what runs in a circle with it,
/// and how its statements bind `name`; "*": what they star, for any name.
std::string imports_of(std::string_view path);
std::string runs_of(std::string_view path);
std::string circle_with(std::string_view path);
std::string binding_of(std::string_view name, std::string_view path);

/// What two versions of a module differ in where others may find another by a name of it
/// (reexports_of): a line for each such name, which it starts with and a \x1f ends.
std::vector<std::string> bound_lines(const extract::FileFacts& facts);

/// What `files` have by the name; `at`: for code at that place of the one that it is.
Workspace::ExportWalk python_exports(Workspace& ws, std::span<const FileId> files, Sid sid,
                                     std::uint32_t at);
/// What the imports `rows` of `file`, which all bind the name, give it.
Workspace::ExportWalk python_imported(Workspace& ws, FileId file,
                                      std::span<const std::uint32_t> rows, Sid sid);

/// python_read() of the one name.
Workspace::ExportWalk python_attribute(Workspace& ws, FileId file, FileId module, Sid sid,
                                       std::uint32_t at);

/// The files of module `spec`, as `file` calls it, and of the one that import `row` of it names.
std::vector<FileId> python_module(Workspace& ws, FileId file, std::string_view spec);
std::vector<FileId> python_named(Workspace& ws, FileId file, std::uint32_t row);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_EXPORTS_HPP
