// What a Ruby class of a given name may be built on, however far up: which of several classes
// called so is meant, nothing proves, so all of them count. The same for every file that writes
// the name, and so worked out once per batch: half of a project's test files say `TestCase`.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_RUBY_BUILT_ON_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_RUBY_BUILT_ON_HPP

#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"

#include <map>
#include <set>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

struct RubyBuiltOn {
    std::vector<SymRef> classes;   // called so, then what those may be built on
    std::vector<SymRef> constants; // called so: each may be a class by another name
    std::set<Sid> qnames;          // of `classes`
    std::vector<Sid> holders;      // qualified names of what has a constant one of them may mean
    std::vector<Sid> names;        // asked for on the way: whoever uses this depends on them
    bool anything = false;         // it may be built on one that nothing here has read
    std::map<Sid, bool> holds;     // by a constant's name: whether one of `classes` has it
};

/// By family and name.
using RubyBuiltOnNames = std::map<std::pair<Sid, Sid>, RubyBuiltOn>;
/// The same -> whether any class or module of the workspace has a constant called so.
using RubyHeldNames = std::map<std::pair<Sid, Sid>, bool>;
/// The same -> whether any method called so runs its block on another object.
using RubyRebindingNames = std::map<std::pair<Sid, Sid>, bool>;

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RUBY_BUILT_ON_HPP
