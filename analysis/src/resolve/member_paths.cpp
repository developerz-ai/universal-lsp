// The ways a type is told by (types::FileTypes::foreign_path): `Repo find()`, `boot(1) parts '[]`.
// Each step is certain, or the whole path unknown.
#include "analysis/extract/type_hints.hpp"
#include "function_types.hpp"
#include "global_types.hpp"
#include "lookup.hpp"
#include "providers.hpp"
#include "signatures.hpp"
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
        const auto [taker, parameter, given] = extract::taken(base);
        const auto [name, passed] = extract::called(base);
        const auto callee = callee_of(taker.empty() ? name : taker, here.enclosing);
        const bool certain = callee.certain() && callee.provenance == Provenance::resolved;
        if (taker.empty()) {
            at = Signatures(*this).given(callee, passed);
        } else if (certain || callee.closed) {
            at = FunctionTypes(*this).taken(Signatures(*this).meant(callee.targets, given),
                                            parameter);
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
