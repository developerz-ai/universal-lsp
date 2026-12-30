#include "hidden_functions.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/extract/vocabulary.hpp"

#include <algorithm>

namespace ulsp::analysis::types {

bool HiddenFunctions::in(std::uint32_t in, TermId type) {
    const auto* const function = behind(type);
    return function != nullptr && nearest(in, function->having) != function->of;
}

bool HiddenFunctions::one_of_several(TermId type) {
    const auto* const function = behind(type);
    return function != nullptr && function->several;
}

std::uint32_t HiddenFunctions::nearest(std::uint32_t def,
                                       const std::vector<std::uint32_t>& having) const {
    auto scope = having.empty() ? extract::kNone : def;
    while (scope != extract::kNone &&
           (std::ranges::find(having, scope) == having.end() || !inside(def, scope))) {
        scope = facts_.defs.parent[scope];
    }
    return scope;
}

bool HiddenFunctions::inside(std::uint32_t def, std::uint32_t scope) const {
    const auto at = facts_.defs.range[def].bytes.begin;
    const auto& around = facts_.defs.range[scope].bytes;
    return at >= around.begin && at < around.end;
}

bool HiddenFunctions::seen_bare(std::uint32_t def, std::uint32_t scope) const {
    const auto& defs = facts_.defs;
    if (!extract::owns_members(defs.kind[scope])) {
        return true;
    }
    // `fun Box.open()` in a class is no `open()` of it.
    return in_classes_ && inside(def, scope) &&
           (defs.modifiers[def] & extract::modifier::receiver) == 0;
}

const HiddenFunctions::Function* HiddenFunctions::behind(TermId type) {
    if (!asked_) {
        return nullptr;
    }
    const auto base = types_.foreign_base(type);
    const auto [found, first] = by_type_.try_emplace(base, nullptr);
    if (!first) {
        return found->second;
    }
    const auto function = types_.external_callee(base);
    const auto taken = function.empty() ? types_.nominal_name(base) : ""; // `on(1)`
    const auto callee =
        function.empty() ? extract::taken(taken).callee : extract::called(function).name;
    if (callee.empty()) {
        return nullptr;
    }
    // `label('a')` and `label('b')` are two types of one function.
    const auto at = types_.callee_seen_at(base);
    const auto [known, fresh] =
        functions_.try_emplace(std::pair(std::string(callee), at.value_or(kNoId)));
    if (fresh) {
        known->second = function_of(known->first.first, at);
    }
    found->second = &known->second;
    return found->second;
}

HiddenFunctions::Function HiddenFunctions::function_of(std::string_view name,
                                                       std::optional<std::uint32_t> at) const {
    Function out;
    const auto& defs = facts_.defs;
    std::vector<std::uint32_t> functions;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (facts_.str(defs.name[d]) != name) {
            continue;
        }
        const auto scope = defs.parent[d];
        const bool bare = scope == extract::kNone || seen_bare(d, scope);
        if (bare && extract::callable(defs.kind[d])) {
            functions.push_back(scope);
        }
        if (bare && scope != extract::kNone) {
            out.having.push_back(scope);
        }
    }
    // Kotlin's `val open = open()` calls the function: a variable there hides none.
    const auto& bindings = facts_.bindings;
    for (std::uint32_t b = 0; !in_classes_ && b < bindings.size(); ++b) {
        const auto scope = bindings.scope[b];
        if (scope != extract::kNone && !extract::owns_members(defs.kind[scope]) &&
            facts_.str(bindings.name[b]) == name) {
            out.having.push_back(scope);
        }
    }
    out.of = at ? nearest(extract::definition_at(facts_, *at), out.having) : extract::kNone;
    out.several = std::ranges::count(functions, out.of) > 1;
    return out;
}

} // namespace ulsp::analysis::types
