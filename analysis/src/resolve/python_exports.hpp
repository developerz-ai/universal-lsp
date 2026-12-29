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

/// extract::top_bindings() of `r` for the name `sid`, from its indexes.
std::vector<extract::TopBinding> top_bindings(const FileRecord& r, Sid sid);

/// Whether definitions bind the name there, and nothing else.
bool only_defined(const FileRecord& r, Sid sid);
/// Whether it is one statement that may bind it, or definitions alone.
bool bound_once(const FileRecord& r, Sid sid);

/// What two versions of a module differ in where others may find another by a name of it
/// (reexports_of): a line for each such name, which it starts with and a \x1f ends.
std::vector<std::string> bound_lines(const extract::FileFacts& facts);

/// What `files` have by the name; `at`: for code at that place of the one that it is.
Workspace::ExportWalk python_exports(Workspace& ws, std::span<const FileId> files, Sid sid,
                                     std::uint32_t at);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_EXPORTS_HPP
