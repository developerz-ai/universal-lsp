// Shared helpers for the Tier 3 suites: parse a text as a language and infer.
#ifndef ULSP_TESTS_ANALYSIS_TYPES_SUPPORT_HPP
#define ULSP_TESTS_ANALYSIS_TYPES_SUPPORT_HPP

#include "../support.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/types/infer.hpp"
#include "analysis/types/rule_index.hpp"

#include <memory>
#include <string>
#include <string_view>

namespace ulsp::analysis::test {

struct Inferred {
    std::unique_ptr<types::RuleIndex> own; // edited rules' index: outlives `types`, which reads it
    parse::TreeHandle tree;
    std::unique_ptr<types::FileTypes> types;
};

/// `text` parsed as `id`, inferred through `index`.
inline Inferred infer_indexed(const types::RuleIndex& index, std::string_view id,
                              std::string_view text, std::uint64_t budget) {
    const auto& lang = language(id);
    auto tree = parse::parse({.language = lang.ts_language(),
                              .bytes = text,
                              .old_tree = nullptr,
                              .included_ranges = {}},
                             {})
                    .value();
    const parse::ParentCache parents; // as during an extraction
    auto types =
        types::infer(index, ts_tree_root_node(tree.get()), text, {.budget = budget, .stop = {}});
    return {.own = nullptr, .tree = std::move(tree), .types = std::move(types)};
}

/// `text` parsed as `id`, inferred with `rules` (a language's own, edited).
inline Inferred infer_with(const types::TypeRules& rules, std::string_view id,
                           std::string_view text, std::uint64_t budget = types::kDefaultBudget) {
    auto own = std::make_unique<types::RuleIndex>(rules, language(id).ts_language());
    auto out = infer_indexed(*own, id, text, budget);
    out.own = std::move(own);
    return out;
}

inline Inferred infer_text(std::string_view id, std::string_view text,
                           std::uint64_t budget = types::kDefaultBudget) {
    const auto* index = types::builtin_rule_index(id);
    if (index == nullptr) {
        throw core::InvariantError("test::infer_text", "no type rules for " + std::string(id),
                                   "use a Tier 3 language");
    }
    return infer_indexed(*index, id, text, budget);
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
