// What a dotted name in the code of a Python file is of, by the file's imports: `app.till.open`
// below `import app`, `core.till` below `from app import core`.
#ifndef ULSP_ENGINE_SRC_EDIT_PYTHON_NAMES_HPP
#define ULSP_ENGINE_SRC_EDIT_PYTHON_NAMES_HPP

#include "analysis/extract/file_facts.hpp"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::edit::detail {

class PythonNames {
public:
    /// `facts` are of the file at `path`, and outlive it.
    PythonNames(const analysis::extract::FileFacts& facts, std::string_view path);

    /// Whether `name` says `module`, the path of one, or something in it: whole, if that is more
    /// than a word, or from a package that an import gives another name. Not by the `app` of an
    /// `import app.till` in the file: what is said by that is written with it.
    bool say(std::string_view name, std::string_view module) const;

private:
    /// A name, and the path of its module.
    std::vector<std::pair<std::string, std::string>> packages_;
    /// By `import app.till`, which gives the name `app`.
    std::vector<std::string> loaded_;
};

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_PYTHON_NAMES_HPP
