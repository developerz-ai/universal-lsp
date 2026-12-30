// The ways a type is told by (types::FileTypes::foreign_path): `Repo find()`, `boot(1) parts '[]`.
// Each step is certain, or the whole path unknown.
#include "analysis/extract/type_hints.hpp"
#include "function_types.hpp"
#include "global_types.hpp"
#include "lookup.hpp"
#include "providers.hpp"
#include "python_uses.hpp"
#include "wrappers.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::RefContext;
using graph::Provenance;

std::optional<TypeIn> Lookup::walk(const TypeIn& at, std::string_view path) {
    std::optional<TypeIn> here = at;
    while (here && !path.empty()) {
        const auto next = extract::first_step(path);
        here = step(*here, path.substr(0, next));
        path.remove_prefix(std::min(next + 1, path.size()));
    }
    return here;
}

Outcome Lookup::callee_of(std::string_view name, std::uint32_t enclosing) {
    return name.starts_with(extract::kProvidedType)
               ? Providers(*this).handed(name.substr(extract::kProvidedType.size()), enclosing)
               : by_name(name, RefContext::call, enclosing);
}

std::optional<TypeIn> Lookup::follow(std::string_view path, const TypeIn& here, bool called) {
    // `repo = makeRepo(); repo.find()`: the callee, proven, and its declared
    // type. A path (`makeRepo() find()`, `Repo store`) then walks members of
    // types from other files, each hop certain or the whole path unknown.
    const auto end = extract::first_step(path);
    const auto base = path.substr(0, end);
    path.remove_prefix(std::min(end + 1, path.size()));
    std::optional<TypeIn> at;
    if (called || base.ends_with(')')) {
        const auto [taker, parameter] = extract::taken(base);
        const auto name = taker.empty() ? base.substr(0, base.find("()")) : taker;
        const auto callee = callee_of(name, here.enclosing);
        const bool certain = callee.certain() && callee.provenance == Provenance::resolved;
        FunctionTypes functions(*this);
        if (!taker.empty() && (certain || callee.closed)) {
            at = functions.taken(callee.targets, parameter);
        } else if (self_.language == "python" || name.starts_with(extract::kProvidedType)) {
            // Two of a name are no overloads.
            at = certain ? PythonUses(*this).given_by(callee.targets.front()) : std::nullopt;
        } else if (certain || (taker.empty() && functions.overloads(callee))) {
            at = functions.given_bare(callee.targets, name, here.enclosing);
        }
    } else if (path.starts_with(extract::kClassItself) &&
               variable_named(extract::untagged(base), here.enclosing)) {
        return std::nullopt; // `Repo.create()` where a variable is called Repo: not the class
    } else if (path.starts_with(extract::kClassItself) &&
               GlobalTypes(*this).window(base, here.enclosing)) { // `window . h app`
        path.remove_prefix(std::min(extract::kClassItself.size() + 1, path.size()));
        at = here;
        at->type = GlobalTypes::kOfWindow;
    } else {
        at = Wrappers::read(base, here);
    }
    return at ? walk(*at, path) : std::nullopt;
}

} // namespace ulsp::analysis::resolve
