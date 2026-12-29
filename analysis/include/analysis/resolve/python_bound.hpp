// What a Python module has by a name: what the statements give that can be the last to bind it
// (extract::TopBinding), each followed into the module that it takes the name from. The one rule
// for everybody who asks, the resolver and the index alike: one thing, and nothing that no file
// here says, is what the name means; of anything else it is a guess.
#ifndef ULSP_ANALYSIS_RESOLVE_PYTHON_BOUND_HPP
#define ULSP_ANALYSIS_RESOLVE_PYTHON_BOUND_HPP

#include "analysis/extract/python_names.hpp"
#include "analysis/resolve/types.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

/// The modules of who asks: where an import leads, and what a file binds.
class PythonModules {
public:
    /// What `from pkg import coins` names.
    struct Named {
        std::vector<FileId> module; // `pkg`; none: it is not here
        std::vector<FileId> beside; // the file of it that is called `coins`
    };

    PythonModules() = default;
    PythonModules(const PythonModules&) = delete;
    PythonModules& operator=(const PythonModules&) = delete;
    PythonModules(PythonModules&&) = delete;
    PythonModules& operator=(PythonModules&&) = delete;
    virtual ~PythonModules() = default;

    /// Null: nobody here says what `file` binds.
    virtual const extract::FileFacts* facts(FileId file) = 0;
    /// extract::top_bindings() of a file that has facts.
    virtual std::vector<extract::TopBinding> bindings(FileId file, std::string_view name);
    /// What import `row` of `file` names; `item`: what it takes of the module, "" for all of it.
    virtual Named named(FileId file, std::uint32_t row, std::string_view item) = 0;
};

struct PythonBound {
    std::vector<SymRef> defs;    // by file and row
    std::vector<FileId> modules; // `from . import coins`: the name is the file
    /// Those of one name in one file are one thing: which of them is not told here.
    std::uint32_t things = 0;
    bool unseen = false; // it may be what a module that is not here has
    bool sure = false;   // some statement binds it, whatever else runs
    /// The imports (file, row) that another file may lead elsewhere when it comes or goes.
    std::vector<std::pair<FileId, std::uint32_t>> open;

    /// It is the one thing that it names.
    bool one() const { return things == 1 && !unseen; }
};

/// What `files`, the ones of a module, have by `name`. `at`: for code that runs at that place of
/// it (extract::runs_at), which finds what stands above.
PythonBound python_bound(PythonModules& modules, std::span<const FileId> files,
                         std::string_view name, std::uint32_t at = extract::kNone);

/// What import `row` of `file` takes by `item`, as its module calls it; "": the module itself.
PythonBound python_taken(PythonModules& modules, FileId file, std::uint32_t row,
                         std::string_view item);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_PYTHON_BOUND_HPP
