#include "index/syntax_text.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/parse/injections.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/tree_walk.hpp"
#include "engine/core/error.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace ulsp::indexer {

using analysis::extract::quotes_lost_at;

SyntaxText::SyntaxText(const analysis::parse::Language& language,
                       const analysis::parse::LanguageRegistry& languages, std::string_view text,
                       const std::stop_token& stop)
    : languages_(languages), text_(text) {
    own_.language = &language;
    if (auto parsed = analysis::parse::parse({language.ts_language(), text_, nullptr, {}}, stop)) {
        own_.tree = std::move(parsed.value());
        own_.quotes_lost = quotes_lost_at(ts_tree_root_node(own_.tree.get()), text_);
    }
}

const SyntaxText::Tree* SyntaxText::covering(std::uint32_t offset,
                                             const std::stop_token& stop) const {
    if (own_.tree == nullptr) {
        return nullptr;
    }
    if (!injected(offset, stop)) {
        return &own_;
    }
    const auto* trees = embedded(stop);
    if (trees == nullptr) {
        return nullptr;
    }
    const auto found = std::ranges::find_if(*trees, [&](const Tree& tree) {
        return std::ranges::any_of(tree.ranges, [&](const TSRange& r) {
            return r.start_byte <= offset && offset < r.end_byte;
        });
    });
    return found == trees->end() ? &own_ : &*found;
}

std::vector<const SyntaxText::Tree*> SyntaxText::trees(const std::stop_token& stop) const {
    std::vector<const Tree*> out{&own_};
    if (const auto* trees = own_.tree ? embedded(stop) : nullptr) {
        std::ranges::transform(*trees, std::back_inserter(out),
                               [](const Tree& tree) { return &tree; });
    }
    return out;
}

std::uint32_t SyntaxText::index_of(const Tree& tree) const {
    if (&tree == &own_) {
        return 0;
    }
    const auto at = std::ranges::find_if(embedded_, [&](const Tree& t) { return &t == &tree; });
    return static_cast<std::uint32_t>(at - embedded_.begin()) + 1;
}

bool SyntaxText::injected(std::uint32_t offset, const std::stop_token& stop) const {
    const auto injections = own_.language->injections_query();
    if (injections == nullptr) {
        return false;
    }
    const auto around =
        analysis::parse::find_injections(*injections, ts_tree_root_node(own_.tree.get()), text_,
                                         {.match_limit = own_.language->rules().match_limit,
                                          .stop = stop,
                                          .locals = nullptr,
                                          .from = offset,
                                          .to = offset + 1});
    return around.run.cancelled || std::ranges::any_of(around.regions, [&](const auto& region) {
               return std::ranges::any_of(region.ranges, [&](const TSRange& r) {
                   return r.start_byte <= offset && offset < r.end_byte;
               });
           });
}

const std::deque<SyntaxText::Tree>* SyntaxText::embedded(const std::stop_token& stop) const {
    try {
        embedded_asked_.call([&] { embedded_ = embed(stop); });
    } catch (const core::Cancelled&) { // not read once and for all
        return nullptr;
    }
    return &embedded_;
}

std::deque<SyntaxText::Tree> SyntaxText::embed(const std::stop_token& stop) const {
    std::deque<Tree> out;
    const auto injections = own_.language->injections_query();
    if (injections == nullptr) {
        return out;
    }
    const auto cancelled = [] {
        return core::Cancelled("indexer::SyntaxText", "stopped among what a file embeds",
                               "none: whoever asks next reads it");
    };
    auto scan = analysis::parse::find_injections(
        *injections, ts_tree_root_node(own_.tree.get()), text_,
        {.match_limit = own_.language->rules().match_limit, .stop = stop, .locals = nullptr});
    if (scan.run.cancelled) {
        throw cancelled();
    }
    for (auto& region : scan.regions) {
        const auto* guest = languages_.find_by_name(region.language_name);
        if (guest == nullptr) {
            continue;
        }
        auto parsed =
            analysis::parse::parse({guest->ts_language(), text_, nullptr, region.ranges}, stop);
        if (!parsed) {
            throw cancelled();
        }
        Tree& tree = out.emplace_back();
        tree.language = guest;
        tree.tree = std::move(parsed.value());
        tree.quotes_lost = quotes_lost_at(ts_tree_root_node(tree.tree.get()), text_);
        tree.ranges = std::move(region.ranges);
    }
    return out;
}

const SyntaxText::NoCode& SyntaxText::no_code(const Tree& tree) const {
    tree.walked.call([&] {
        const TSNode root = ts_tree_root_node(tree.tree.get());
        NoCode out;
        std::vector<std::optional<bool>> known; // by grammar symbol, whether it is a comment
        analysis::extract::ProseFinder prose(root, text_, false);
        (void)analysis::parse::walk_tree(
            root,
            [&](TSNode node) {
                const std::size_t symbol = ts_node_symbol(node);
                known.resize(std::max(known.size(), symbol + 1));
                if (!known[symbol]) {
                    known[symbol] =
                        analysis::parse::type_of(node).find("comment") != std::string_view::npos;
                }
                const auto begin = ts_node_start_byte(node);
                if (*known[symbol] && (out.comments.empty() || begin >= out.comments.back().end)) {
                    out.comments.push_back({begin, ts_node_end_byte(node)});
                }
                prose.enter(node);
                return true;
            },
            [&] { prose.leave(); });
        out.prose = prose.take();
        tree.no_code = std::move(out);
    });
    return tree.no_code;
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
