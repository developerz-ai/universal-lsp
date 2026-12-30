#include "hidden_functions.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/extract/vocabulary.hpp"

#include <algorithm>
#include <tuple>

namespace ulsp::analysis::types {

bool HiddenFunctions::in(std::uint32_t in, std::uint32_t at, TermId type) {
    const auto* const function = behind(type);
    return function != nullptr && function->named != nullptr &&
           nearest(in, at, *function->named) != function->of;
}

bool HiddenFunctions::one_of_several(TermId type) {
    const auto* const function = behind(type);
    return function != nullptr && function->several;
}

HiddenFunctions::Place HiddenFunctions::nearest(std::uint32_t def, std::uint32_t at,
                                                const Named& named) const {
    for (auto scope = def;; scope = facts_.defs.parent[scope]) {
        const auto here = std::ranges::equal_range(named.having, scope, {}, &Place::scope);
        const bool around = scope == extract::kNone || inside(def, scope);
        for (auto each = here.end(); around && each != here.begin();) {
            --each;
            if (each->block.empty() || (at >= each->block.begin && at < each->block.end)) {
                return *each;
            }
        }
        if (scope == extract::kNone) {
            return {};
        }
    }
}

bool HiddenFunctions::inside(std::uint32_t def, std::uint32_t scope) const {
    const auto at = facts_.defs.range[def].bytes.begin;
    const auto& around = facts_.defs.range[scope].bytes;
    return at >= around.begin && at < around.end;
}

bool HiddenFunctions::seen_bare(std::uint32_t def) const {
    const auto& defs = facts_.defs;
    const auto kind = defs.kind[def];
    if (!in_classes_ && (kind == extract::DefKind::method || kind == extract::DefKind::field)) {
        return false; // `{ open: () => {} }`, wherever the object stands
    }
    const auto scope = defs.parent[def];
    if (scope == extract::kNone || !extract::owns_members(defs.kind[scope])) {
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
                                                       std::optional<std::uint32_t> at) {
    if (!read_) {
        read_names();
        read_ = true;
    }
    const auto named = names_.find(name);
    if (named == names_.end()) {
        return {};
    }
    Function out;
    out.named = &named->second;
    if (at) {
        out.of = nearest(extract::definition_at(facts_, *at), *at, named->second);
    }
    out.several = std::ranges::count(named->second.functions, out.of.scope) > 1;
    return out;
}

void HiddenFunctions::read_names() {
    const auto have = [&](extract::StrRef name, std::uint32_t scope, extract::Span block) {
        if (scope != extract::kNone || !block.empty()) {
            names_[std::string(facts_.str(name))].having.push_back(
                {.scope = scope, .block = block});
        }
    };
    const auto& defs = facts_.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (!seen_bare(d)) {
            continue;
        }
        if (extract::callable(defs.kind[d])) {
            names_[std::string(facts_.str(defs.name[d]))].functions.push_back(defs.parent[d]);
        }
        have(defs.name[d], defs.parent[d], facts_.block_of(d));
    }
    // Kotlin's `val open = open()` calls the function: a variable there hides none.
    const auto& bindings = facts_.bindings;
    for (std::uint32_t b = 0; !in_classes_ && b < bindings.size(); ++b) {
        const auto scope = bindings.scope[b];
        if (scope == extract::kNone || !extract::owns_members(defs.kind[scope])) {
            have(bindings.name[b], scope,
                 bindings.region.empty() ? extract::Span{} : bindings.region[b]);
        }
    }
    for (auto& [name, named] : names_) {
        std::ranges::sort(named.having, {}, [](const Place& each) {
            return std::tuple(each.scope, each.block.begin, ~each.block.end);
        });
    }
}

} // namespace ulsp::analysis::types
