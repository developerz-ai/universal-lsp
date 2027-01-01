#include "lsp/told_apart.hpp"

#include "analysis/extract/arity.hpp"
#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "engine/index/symbol_parts.hpp"
#include "lsp/alike_defs.hpp"
#include "lsp/receivers.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::RefContext;

/// Leaves those of `found` that are `wanted`, where there are any.
void prefer(std::vector<Symbol>& found, const auto& wanted) {
    if (std::ranges::any_of(found, wanted)) {
        std::erase_if(found, std::not_fn(wanted));
    }
}

/// Whether function `def` takes so many arguments, or its text does not tell.
bool takes(const FileFacts& facts, std::uint32_t def, std::uint8_t passed) {
    const auto& arity = *facts.arity;
    const auto at = std::ranges::lower_bound(arity.function, def);
    if (at == arity.function.end() || *at != def) {
        return true;
    }
    const auto row = static_cast<std::size_t>(at - arity.function.begin());
    return arity.least[row] <= passed &&
           (arity.most[row] == analysis::extract::kAnyArity || passed <= arity.most[row]);
}

/// A method and a field of one name, which Java and Kotlin have side by side: the place says which
/// it wants. Kotlin calls a property too, `val run: (Int) -> Int`, where no method takes what the
/// call passes: where one takes as many, of types that nobody has compared, both stay.
void by_use(const FileFacts& facts, std::uint32_t ref, std::vector<Symbol>& found) {
    const auto calls = [&](const Symbol& each) {
        return analysis::extract::callable(facts.defs.kind[each.def]);
    };
    const bool handed = facts.refs.behind_colons(ref); // `this:: total`: in Java a method
    const auto context = facts.refs.context[ref];
    if (context == RefContext::call || (handed && facts.language == "java")) {
        const auto passed = facts.arity->passes(ref);
        const bool runs = facts.language == "java" || !passed ||
                          std::ranges::any_of(found, [&](const Symbol& each) {
                              return calls(each) && takes(facts, each.def, *passed);
                          });
        if (facts.language == "java" || !runs || passed == 0) {
            prefer(found, [&](const Symbol& each) { return calls(each) == runs; });
        }
    } else if ((context == RefContext::read || context == RefContext::write) && !handed) {
        prefer(found, std::not_fn(calls));
    }
}

/// Whether `each` is a type or what makes one, which go by one name together.
bool of_a_type(const FileFacts& facts, const Symbol& each) {
    const auto& defs = facts.defs;
    const auto around = defs.parent[each.def];
    return analysis::extract::names_type(defs.kind[each.def]) ||
           (around != kNone && facts.str(defs.name[around]) == facts.str(defs.name[each.def]));
}

/// Overloads: what declares one function twice stays together.
void by_overload(Asked& ask, std::uint32_t ref, std::vector<Symbol>& found) {
    const FileFacts& facts = ask.facts;
    Places places(ask.service);
    std::vector<std::vector<Symbol>> functions;
    std::vector<Def> firsts;
    for (Symbol& each : found) {
        auto its = def_of(ask.service, places, ask.ctx.snap, each, ask.stop);
        if (!its) {
            continue;
        }
        const auto known = std::ranges::find_if(
            firsts, [&](const Def& first) { return in_one_type(first, *its) == Fit::same; });
        if (known == firsts.end()) {
            firsts.push_back(std::move(*its));
            functions.push_back({std::move(each)});
        } else {
            functions[static_cast<std::size_t>(known - firsts.begin())].push_back(std::move(each));
        }
    }
    const auto passed = ref == kNone ? std::nullopt : facts.arity->passes(ref);
    if (passed) {
        const auto taking = [&](const std::vector<Symbol>& function) {
            return std::ranges::any_of(
                function, [&](const Symbol& each) { return takes(facts, each.def, *passed); });
        };
        if (std::ranges::any_of(functions, taking)) {
            std::erase_if(functions, std::not_fn(taking));
        }
    }
    found.clear();
    for (auto& function : functions) {
        for (Symbol& each : function) {
            each.certain = each.certain && functions.size() == 1;
            found.push_back(std::move(each));
        }
    }
}

} // namespace

void tell_apart(Asked& ask, const Cursor& cursor, std::vector<Symbol>& found) {
    if (found.size() < 2) {
        return;
    }
    const FileFacts& facts = ask.facts;
    const auto of_type = [&](const Symbol& each) {
        return (facts.defs.modifiers[each.def] & analysis::extract::modifier::static_) != 0;
    };
    if (static_apart(facts.language) && std::ranges::any_of(found, of_type) &&
        !std::ranges::all_of(found, of_type)) {
        if (const auto instance = asked_of_instance(ask, cursor)) {
            std::erase_if(found, [&](const Symbol& each) { return of_type(each) == *instance; });
        } else {
            for (Symbol& each : found) {
                each.certain = false;
            }
        }
    }
    if (found.size() < 2 || !indexer::overloads(facts.language) ||
        std::ranges::any_of(found, [&](const Symbol& each) { return of_a_type(facts, each); })) {
        return;
    }
    const auto ref = cursor.kind == Cursor::Kind::reference ? cursor.index : kNone;
    if (ref != kNone && (facts.language == "java" || facts.language == "kotlin")) {
        by_use(facts, ref, found);
    }
    by_overload(ask, ref, found);
}

} // namespace ulsp::lsp::detail
