// Scala's `class Till` and `object Till`: two definitions of one whole name, each meant where the
// other cannot be. A type is the class, a receiver (`Till.open()`) the object.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_COMPANIONS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_COMPANIONS_HPP

#include "outcome.hpp"
#include "workspace.hpp"

namespace ulsp::analysis::resolve {

class Companions {
public:
    explicit Companions(Workspace& ws) : ws_(ws) {}

    /// `o`, what a name leads to, without what a use of it as `context` does not mean.
    Outcome meant(Outcome o, extract::RefContext context) const;

    /// `target` is an `object`, or in one, or in no type: what `Till.open` can name.
    bool reached_by_name(SymRef target) const;

private:
    bool is_object(SymRef target) const;
    /// `Till(1)` calls the object's `apply` where it writes one.
    bool applies(SymRef object) const;

    Workspace& ws_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_COMPANIONS_HPP
