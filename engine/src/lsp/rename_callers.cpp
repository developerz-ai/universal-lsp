#include "lsp/rename_callers.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/resolve/family.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <set>
#include <utility>

namespace ulsp::lsp::detail {

using analysis::extract::name_byte;
using analysis::graph::NodeKind;

bool constructor_name(std::string_view name) {
    constexpr std::array<std::string_view, 6> names{"__init__",    "__new__",     "initialize",
                                                    "constructor", "__construct", "init"};
    return std::ranges::find(names, name) != names.end();
}

std::string_view table_token(std::string_view language) {
    const auto speech = analysis::resolve::program_of(language);
    return speech == "python" || speech == "ruby" ? "**" : speech == "php" ? "..." : "";
}

std::vector<std::uint32_t> tables_given(const DocView& view, std::string_view language) {
    std::vector<std::uint32_t> out;
    const auto token = table_token(language);
    const auto tree = view.tree();
    const std::string_view text = view.text();
    for (auto at = token.empty() ? text.npos : text.find(token); at != text.npos;
         at = text.find(token, at + token.size())) {
        const auto begin = static_cast<std::uint32_t>(at);
        TSNode node = ts_node_named_descendant_for_byte_range(ts_tree_root_node(tree.get()), begin,
                                                              begin + 1);
        const std::string_view type = ts_node_type(node);
        if (type != "dictionary_splat" && type != "hash_splat_argument" &&
            type != "variadic_unpacking") {
            continue;
        }
        node = ts_node_parent(node);
        node = std::string_view(ts_node_type(node)) == "argument" ? ts_node_parent(node) : node;
        const std::string_view around = ts_node_type(node); // not of `{**a, **b}`
        if (around.ends_with("arguments") || around.ends_with("argument_list")) {
            out.push_back(begin);
        }
    }
    return out;
}

bool Holders::operator()(std::string_view name) {
    const auto [it, fresh] = known_.try_emplace(std::string(name), false);
    if (fresh) {
        for_same_name_rows(snap_, name, language_, [&](Row row) {
            const auto kind = snap_.symbols().kind[row];
            it->second =
                kind == NodeKind::field || kind == NodeKind::variable || kind == NodeKind::constant;
            return !it->second;
        });
    }
    return it->second;
}

namespace {

/// `code` names an argument `name`: `size: 1`, `size=1`.
bool names_argument(std::string_view code, std::string_view name) {
    for (auto at = code.find(name); at != std::string_view::npos; at = code.find(name, at + 1)) {
        const auto after = code.find_first_not_of(" \t", at + name.size());
        if ((at == 0 || !name_byte(code[at - 1])) && after != std::string_view::npos &&
            (code[after] == ':' || code[after] == '=') &&
            !code.substr(after + 1).starts_with('=') && !code.substr(after + 1).starts_with(':')) {
            return true;
        }
    }
    return false;
}

/// A file may call a function through a value that holds it, or the class it makes an object
/// of, and name neither: `kind.new(size: 1)`, `Take(new(size: 1))`, `$kind(size: 1)`.
bool calls_a_value(std::string_view language, std::string_view code, bool constructs) {
    const auto has = [&](std::string_view part) { return code.find(part) != code.npos; };
    const auto speech = analysis::resolve::program_of(language);
    return (speech == "ruby" && constructs && has(".new")) ||
           (speech == "csharp" && constructs && (has("new(") || has("new ("))) ||
           (speech == "php" && has("$"));
}

/// Python: the same, `kind(size=1)`, `kinds[name](size=1)`, `self.form_class(size=1)`, told by
/// the facts: what the label's call names is no function, class or import of the file.
bool labels_a_value(const FileFacts& facts, std::string_view parameter, Holders& holds) {
    const auto& refs = facts.refs;
    std::optional<std::set<std::string_view>> named; // read for the first call that asks
    const auto known = [&](std::string_view name) {
        if (!named) {
            named.emplace();
            const auto& defs = facts.defs;
            for (std::uint32_t d = 0; d < defs.size(); ++d) {
                if (analysis::extract::callable(defs.kind[d]) ||
                    analysis::extract::names_type(defs.kind[d])) {
                    named->insert(facts.str(defs.name[d]));
                }
            }
            for (const auto& bound : facts.imports.bound_names) {
                named->insert(facts.str(bound));
            }
        }
        return named->contains(name);
    };
    for (std::size_t k = 0; k < refs.keyword_labels.size(); ++k) {
        if (facts.str(refs.name[refs.keyword_labels[k]]) != parameter) {
            continue;
        }
        const auto call = refs.keyword_calls[k];
        if (call == kNone ||
            (refs.receiver[call].length == 0 ? !known(facts.str(refs.name[call]))
                                             : holds(facts.str(refs.name[call])))) {
            return true;
        }
    }
    return false;
}

} // namespace

std::vector<ViewPtr> callers(Service& service, const Context& ctx, const FileFacts& facts,
                             const Function& function, std::string_view parameter) {
    std::vector<ViewPtr> views;
    if (!ctx.snap) {
        return views;
    }
    Holders holds(*ctx.snap, facts.language);
    const auto family = [&languages = ctx.snap->languages()](std::string_view language) {
        return languages.family(analysis::resolve::program_of(language));
    };
    for (const auto& record : ctx.snap->files()) {
        if (record->is_config() || record->path == ctx.relative ||
            family(record->extracted->summary().language) != family(facts.language)) {
            continue;
        }
        const auto words = record->extracted->beside().words;
        const auto has_one = [&](const Names& names) {
            return std::ranges::any_of(names, [&](const std::string& name) {
                return analysis::extract::may_have(words, name);
            });
        };
        if (!analysis::extract::may_have(words, parameter)) {
            // Its name may stand in a table that is made elsewhere. Every file of a language
            // may say `__init__`: the type's name counts.
            const auto token = table_token(facts.language);
            const bool calls = std::ranges::any_of(function.called, [&](const std::string& name) {
                return !constructor_name(name) && analysis::extract::may_have(words, name);
            });
            auto view = calls && !token.empty() ? source_view(service, ctx, record->path) : nullptr;
            if (view && view->text().find(token) != std::string::npos) {
                views.push_back(std::move(view));
            }
            continue;
        }
        const auto& extracted = *record->extracted;
        const bool named = has_one(function.called) || has_one(function.heirs) ||
                           (facts.language == "python" && extracted.failure.empty() &&
                            labels_a_value(*extracted.full(), parameter, holds));
        if (!named && facts.language == "python") {
            continue;
        }
        auto view = source_view(service, ctx, record->path);
        if (view && (named || (names_argument(view->text(), parameter) &&
                               calls_a_value(facts.language, view->text(), function.constructs)))) {
            views.push_back(std::move(view));
        }
    }
    return views;
}

} // namespace ulsp::lsp::detail
