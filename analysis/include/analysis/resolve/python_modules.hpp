// Which files a Python import names, over an indexed file set.
#ifndef ULSP_ANALYSIS_RESOLVE_PYTHON_MODULES_HPP
#define ULSP_ANALYSIS_RESOLVE_PYTHON_MODULES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/js_modules.hpp"

#include <functional>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// Where a statement finds its module. Python takes the first root of sys.path that has it, and
/// which folders are roots, whoever starts the program says.
struct PythonLead {
    /// By each root that may be the first to have it: the files there that the statement names. One
    /// where that is told, none where no file here is the module.
    std::vector<std::vector<FileId>> places;
    /// It is a library's module: with a place, one or the other.
    bool outside = false;

    bool sure() const { return places.size() + (outside ? 1U : 0U) == 1; }

    /// All of `places`, each file once.
    std::vector<FileId> files() const;

    friend bool operator==(const PythonLead&, const PythonLead&) = default;
};

/// What `from spec import members...` in the file `importer`, whose facts those are, names: the
/// module, and those of `members` that are modules of the package it is.
PythonLead python_lead(std::string_view importer, const extract::FileFacts& facts,
                       std::string_view spec, std::span<const std::string_view> members,
                       const ModuleFileLookup& lookup);

/// Whether `name`, which an import of the file `importer` starts with, is a package or a module
/// that it finds here. One in it that is not here, `name.till`, is no library's then: it was moved,
/// or a build makes it. `folder`: whether one has a file of Python, by which it is a package
/// without an
/// `__init__.py` as well (PEP 420).
bool python_package(const extract::FileFacts& facts, std::string_view importer,
                    std::string_view name, const ModuleFileLookup& lookup,
                    const std::function<bool(std::string_view)>& folder);

/// Whether an import of `importer` calls the module `first` of its own folder by the folder too:
/// `from app import store` or `from .store import Till` in app/main.py. The file is not run as a
/// script then, and its `import store` is a library's.
bool called_by_folder(const extract::FileFacts& facts, std::string_view importer,
                      std::string_view first);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_PYTHON_MODULES_HPP
