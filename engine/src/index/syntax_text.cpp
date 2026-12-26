#include "index/syntax_text.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/parse/injections.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "engine/core/error.hpp"

#include <utility>

namespace ulsp::indexer {

using analysis::extract::quotes_lost_at;

SyntaxText::SyntaxText(const analysis::parse::Language& language,
                       const analysis::parse::LanguageRegistry& languages, std::string_view text,
                       const std::stop_token& stop)
    : text_(text) {
    Tree& own = trees_.emplace_back();
    own.language = &language;
    auto parsed = analysis::parse::parse({language.ts_language(), text_, nullptr, {}}, stop);
    if (!parsed) {
        return;
    }
    own.tree = std::move(parsed.value());
    own.quotes_lost = quotes_lost_at(ts_tree_root_node(own.tree.get()), text_);
    embed(languages, stop);
}

void SyntaxText::embed(const analysis::parse::LanguageRegistry& languages,
                       const std::stop_token& stop) {
    const Tree& own = trees_.front();
    const auto injections = own.language->injections_query();
    if (injections == nullptr) {
        whole_ = true;
        return;
    }
    auto scan = analysis::parse::find_injections(
        *injections, ts_tree_root_node(own.tree.get()), text_,
        {.match_limit = own.language->rules().match_limit, .stop = stop, .locals = nullptr});
    for (auto& region : scan.regions) {
        const auto* guest = languages.find_by_name(region.language_name);
        if (guest == nullptr) {
            continue;
        }
        auto parsed =
            analysis::parse::parse({guest->ts_language(), text_, nullptr, region.ranges}, stop);
        if (!parsed) {
            return;
        }
        Tree& tree = trees_.emplace_back();
        tree.language = guest;
        tree.tree = std::move(parsed.value());
        tree.quotes_lost = quotes_lost_at(ts_tree_root_node(tree.tree.get()), text_);
        tree.ranges = std::move(region.ranges);
    }
    whole_ = !scan.run.cancelled;
}

const analysis::parse::LocalsIndex* SyntaxText::locals(const Tree& tree,
                                                       const std::stop_token& stop) const {
    try {
        tree.asked.call([&] {
            const auto found = tree.language->scope_query();
            if (found == nullptr) {
                return;
            }
            analysis::parse::RunResult result;
            auto index = analysis::parse::LocalsIndex::build(
                *found, ts_tree_root_node(tree.tree.get()), text_,
                {.match_limit = tree.language->rules().match_limit,
                 .stop = stop,
                 .locals = nullptr},
                result);
            if (result.cancelled) {
                throw core::Cancelled("indexer::SyntaxText", "stopped among a file's scopes",
                                      "none: whoever asks next reads them");
            }
            tree.locals.emplace(std::move(index));
        });
    } catch (const core::Cancelled&) { // not read once and for all
        return nullptr;
    }
    return tree.locals ? &*tree.locals : nullptr;
}

} // namespace ulsp::indexer
