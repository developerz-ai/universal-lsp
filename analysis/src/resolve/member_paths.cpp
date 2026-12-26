// The ways a type is told by (types::FileTypes::foreign_path): `Repo find()`, `boot(1) parts '[]`.
// Each step is certain, or the whole path unknown.
#include "analysis/extract/type_hints.hpp"
#include "lookup.hpp"
#include "providers.hpp"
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
        if (!callee.certain() || callee.provenance != Provenance::resolved) {
            return std::nullopt;
        }
        const auto target = callee.targets.front();
        at = taker.empty() ? type_of(target) : taken(target, parameter);
    } else if (path.starts_with(extract::kClassItself) &&
               variable_named(extract::untagged(base), here.enclosing)) {
        return std::nullopt; // `Repo.create()` where a variable is called Repo: not the class
    } else {
        at = Wrappers::read(base, here);
    }
    return at ? walk(*at, path) : std::nullopt;
}

std::optional<TypeIn> Lookup::taken(SymRef target, std::uint32_t parameter) {
    constexpr std::string_view kRest = "...";
    if (target.def == extract::kNone) {
        return std::nullopt;
    }
    auto list = rec(target.file).surface().parameters_of(target.def);
    if (list.size() < 2) {
        return std::nullopt;
    }
    list = list.substr(1, list.size() - 2);
    for (std::uint32_t at = 0;; ++at) {
        const auto end = extract::first_step(list);
        auto type = list.substr(0, end);
        const bool rest = type.starts_with(kRest);
        type.remove_prefix(rest ? kRest.size() : 0);
        if (rest || at == parameter) {
            if (type.empty()) {
                return std::nullopt;
            }
            const auto in =
                Wrappers::read(type, {.type = {}, .file = target.file, .enclosing = target.def});
            return rest ? step(in, extract::kIndexStep) : std::optional(in);
        }
        if (end == list.size()) {
            return std::nullopt;
        }
        list.remove_prefix(end + 1);
    }
}

} // namespace ulsp::analysis::resolve
