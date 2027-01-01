// The directories that Python reads a module's name below. No file says which those are, so what an
// import led to tells: app/till.py for `import app.till` was found from the workspace's root.
#ifndef ULSP_ENGINE_SRC_EDIT_PYTHON_ROOTS_HPP
#define ULSP_ENGINE_SRC_EDIT_PYTHON_ROOTS_HPP

#include "analysis/resolve/import_files.hpp"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::edit::detail {

/// Where an absolute import found something.
struct PythonPlace {
    std::string module; // the path of the one it names: `app/till`
    std::string root;   // the directory it is found from; "" for the workspace's
};

/// The path that a module's name says: `app/till` for `app/till.py` and `app/till/__init__.py`.
std::string module_path(std::string_view file);

/// How `file` was found by `import <spec>`, or by `from <spec> import <taken>`. nullopt: its path
/// does not end as the import says.
std::optional<PythonPlace> python_place(std::string_view file, std::string_view spec,
                                        std::span<const std::string_view> taken);

/// The directories that `files` are found from by such an import, sorted. More than one: it may
/// mean the module of either.
std::vector<std::string> python_roots(const std::vector<std::string>& files, std::string_view spec,
                                      std::span<const std::string_view> taken);

/// The directory that holds the outermost package around the file at `path`: who imports the file
/// as a part of that package has Python search there. nullopt: it is in no package.
std::optional<std::string> package_holder(const analysis::resolve::ImportFiles& files,
                                          std::string_view path);

/// Whether the project says that Python searches `src/`: a setting of a file at `root` that
/// packages or tests it, `where = ["src"]` or `pythonpath = src`, and not the word alone.
bool searches_src(const std::filesystem::path& root);

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_PYTHON_ROOTS_HPP
