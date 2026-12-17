// Shared helpers for the Tier 3 suites: parse a text as a language and infer.
#ifndef ULSP_TESTS_ANALYSIS_TYPES_SUPPORT_HPP
#define ULSP_TESTS_ANALYSIS_TYPES_SUPPORT_HPP

#include "../support.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/types/infer.hpp"

#include <memory>
#include <string>
#include <string_view>

namespace ulsp::analysis::test {

struct Inferred {
    parse::TreeHandle tree;
    std::unique_ptr<types::FileTypes> types;
};

/// `text` parsed as `id`, inferred with `rules` (a language's own, or edited).
inline Inferred infer_with(const types::TypeRules& rules, std::string_view id,
                           std::string_view text, std::uint64_t budget = types::kDefaultBudget) {
    const auto& lang = language(id);
    auto tree = parse::parse({.language = lang.ts_language(),
                              .bytes = text,
                              .old_tree = nullptr,
                              .included_ranges = {}},
                             {})
                    .value();
    auto types =
        types::infer(rules, ts_tree_root_node(tree.get()), text, {.budget = budget, .stop = {}});
    return {.tree = std::move(tree), .types = std::move(types)};
}

inline Inferred infer_text(std::string_view id, std::string_view text,
                           std::uint64_t budget = types::kDefaultBudget) {
    const auto* rules = types::builtin_type_rules(id);
    if (rules == nullptr) {
        throw core::InvariantError("test::infer_text", "no type rules for " + std::string(id),
                                   "use a Tier 3 language");
    }
    return infer_with(*rules, id, text, budget);
}

/// The hover type at the first occurrence of `needle` (offset `shift` into it).
inline std::string type_at(const Inferred& in, std::string_view text, std::string_view needle,
                           std::size_t shift = 0) {
    const auto at = text.find(needle);
    if (at == std::string_view::npos) {
        throw core::InvariantError("test::type_at", std::string(needle) + " is not in the text",
                                   "fix the needle");
    }
    const auto found = in.types->at(static_cast<std::uint32_t>(at + shift));
    return found ? found->type : "<none>";
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_TYPES_SUPPORT_HPP
