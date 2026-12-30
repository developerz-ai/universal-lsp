// Which files a Python import names, over an indexed file set.
#ifndef ULSP_ANALYSIS_RESOLVE_PYTHON_MODULES_HPP
#define ULSP_ANALYSIS_RESOLVE_PYTHON_MODULES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/js_modules.hpp"

#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// What `from spec import members...` in the file `importer`, whose facts those are, names: the
/// module, and those of `members` that are modules of the package it is.
std::vector<FileId> python_modules(std::string_view importer, const extract::FileFacts& facts,
                                   std::string_view spec, std::span<const std::string_view> members,
                                   const ModuleFileLookup& lookup);

/// Whether an import of `importer` calls the module `first` of its own folder by the folder too:
/// `from app import store` or `from .store import Till` in app/main.py. The file is not run as a
/// script then, and its `import store` is a library's.
bool called_by_folder(const extract::FileFacts& facts, std::string_view importer,
                      std::string_view first);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_PYTHON_MODULES_HPP
