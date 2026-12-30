// `super().f()` in Python: what follows the class it is written in, in the order Python
// looks for a method (C3). An object of a subclass with several bases has an order of its
// own, where a class that is no base of this one can come next.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_SUPER_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_SUPER_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/types.hpp"
#include "outcome.hpp"
#include "workspace.hpp"

#include <cstdint>
#include <map>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

class Lookup;

class PythonSuper {
public:
    explicit PythonSuper(Lookup& lookup);

    /// `super().name` in a method of `owner`: certain where every order known here leads to
    /// one method. Nothing, where none of its bases has it.
    Outcome next(SymRef owner, std::string_view name, extract::RefContext context);

    /// `cls` and its ancestors, in the order Python asks them; of one that is not here no
    /// definition.
    const std::vector<SymRef>& classes(SymRef cls) { return order(cls).classes; }

    /// The classes that `cls` names as its bases, those that are a guess too.
    const std::vector<SymRef>& named_bases(SymRef cls);

    /// The rows of the methods in the body of `cls`, in the order of its file.
    const std::vector<std::uint32_t>& methods(SymRef cls);

private:
    using Key = std::pair<FileId, std::uint32_t>;

    /// The class and its ancestors, as Python asks them.
    struct Order {
        std::vector<SymRef> classes; // no definition: one that is not here
        bool sure = true;            // false: one of them may stand elsewhere
    };

    /// The class and what is built on it, where that has several bases.
    struct Selves {
        std::vector<SymRef> classes;
        bool every = true; // false: there are too many to ask
    };

    const Order& order(SymRef cls);
    Order linearized(SymRef cls);
    const Selves& selves(SymRef cls);

    Lookup& lookup_;
    Workspace& ws_;

    // Of one file's lookups: a class is asked by every `super()` in it.
    std::map<Key, Order> orders_;
    std::map<Key, Selves> selves_;
    std::map<Key, std::vector<SymRef>> named_bases_;
    std::map<Key, std::vector<std::uint32_t>> methods_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_SUPER_HPP
