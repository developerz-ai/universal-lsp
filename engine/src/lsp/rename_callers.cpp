#include "lsp/rename_callers.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/resolve/family.hpp"
#include "engine/core/error.hpp"
#include "index/name_syntax.hpp"
#include "index/place_verdict.hpp"
#include "lsp/unsaved_documents.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <set>
#include <unordered_map>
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

namespace {

/// Calls `each(there, bound)` for each name that `facts` import: what it is called there, and here.
void each_import(const FileFacts& facts, const auto& each) {
    const auto& imports = facts.imports;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
            const auto at = imports.first_bound[i] + k;
            const auto bound = facts.str(imports.bound_names[at]);
            auto there = at < imports.exported_names.size() ? facts.str(imports.exported_names[at])
                                                            : std::string_view{};
            // Of `import shop.total as sum` in Kotlin the path says it. In Python that is a module.
            if (there.empty() && facts.language != "python") {
                there = indexer::taken_from(facts.str(imports.spec[i]), bound);
            }
            each(there, bound);
        }
    }
}

/// What the files that were read import by another name than it has, by that.
class OtherNames {
public:
    void read(const FileFacts& facts) {
        each_import(facts, [&](std::string_view there, std::string_view bound) {
            if (there != bound && !there.empty() && !bound.empty()) {
                names_[std::string(there)].emplace(bound);
            }
        });
    }

    /// Of `fresh`, those that `called` has not: they are added to it.
    Names of(const Names& fresh, Names& called) const {
        Names out;
        for (const auto& name : fresh) {
            const auto its = names_.find(name);
            if (its == names_.end()) {
                continue;
            }
            for (const auto& other : its->second) {
                if (called.insert(other).second) {
                    out.insert(other);
                }
            }
        }
        return out;
    }

private:
    std::unordered_map<std::string, Names> names_;
};

/// Whether `name`, one that `function` is called by, says that a file may call it. Every file of a
/// language may say `__init__`: of a constructor the type's name counts. Python's `def init()` is a
/// function like any other.
bool tells(const Function& function, std::string_view name) {
    return !(function.constructs && constructor_name(name));
}

} // namespace

Names names_here(const FileFacts& facts, const Names& called) {
    Names out = called;
    each_import(facts, [&](std::string_view there, std::string_view bound) {
        if (called.contains(there)) {
            out.emplace(bound);
        }
    });
    out.erase("");
    return out;
}

Names names_anywhere(Service& service, const Context& ctx, std::string_view language,
                     const Function& function, const std::stop_token& stop) {
    Names called = function.called;
    const auto speech = analysis::resolve::program_of(language);
    if (!ctx.snap || speech == "ruby" || speech == "swift") {
        return called; // which have no other name for what they import
    }
    const auto& languages = ctx.snap->languages();
    const auto documents = unsaved_documents(service, ctx.folder, *ctx.snap, language);
    OtherNames others;
    for (const auto& document : documents) {
        others.read(document.view->facts(stop));
    }
    std::vector<std::uint32_t> unread;
    for (std::uint32_t f = 0; f < ctx.snap->files().size(); ++f) {
        const auto& record = *ctx.snap->files()[f];
        if (!record.is_config() && !shown_otherwise(documents, f) &&
            languages.family(record.extracted->summary().language) == languages.family(language)) {
            unread.push_back(f);
        }
    }
    Names fresh = called;
    std::erase_if(fresh, [&](const std::string& name) { return !tells(function, name); });
    // Each file is read once, and only for a name that it may have: what a repository hands on has
    // a name or two more. One that goes on and on is followed through all that is left, or each
    // name would ask every file.
    constexpr int kAsked = 8;
    for (int asked = 0; !fresh.empty(); ++asked) {
        std::erase_if(unread, [&](std::uint32_t f) {
            if (stop.stop_requested()) {
                throw core::Cancelled("lsp rename", "stopped while imports were read",
                                      "none: the request was cancelled");
            }
            const auto& extracted = *ctx.snap->files()[f]->extracted;
            const auto may_have = [&](const std::string& name) {
                return analysis::extract::may_have(extracted.beside().words, name);
            };
            if (asked < kAsked && std::ranges::none_of(fresh, may_have)) {
                return false;
            }
            others.read(extracted.surface());
            return true;
        });
        fresh = others.of(fresh, called);
    }
    return called;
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
/// the facts: what the label's call names is no function or class of the file, nor imported as one.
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
            // `from till import run as go`, of a `run = open` there, is a value too.
            const auto& imports = facts.imports;
            for (std::size_t k = 0; k < imports.bound_names.size(); ++k) {
                const auto bound = facts.str(imports.bound_names[k]);
                const auto there = k < imports.exported_names.size()
                                       ? facts.str(imports.exported_names[k])
                                       : std::string_view{};
                if (!holds(there.empty() ? bound : there)) {
                    named->insert(bound);
                }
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
                             const Function& function, std::string_view parameter,
                             const std::stop_token& stop) {
    std::vector<ViewPtr> views;
    if (!ctx.snap) {
        return views;
    }
    const auto documents = unsaved_documents(service, ctx.folder, *ctx.snap, facts.language);
    for (const auto& document : documents) {
        if (document.view->language() == nullptr) {
            continue;
        }
        const std::string_view text = document.view->text();
        const auto writes_one = [&](const Names& names) {
            return std::ranges::any_of(names, [&](const std::string& name) {
                return tells(function, name) && indexer::has_word(text, name);
            });
        };
        const auto token = table_token(facts.language);
        const bool named = writes_one(function.called) || writes_one(function.heirs);
        // Of one with no scopes, a template, nothing more is asked than whether it has both words.
        const bool labels =
            indexer::has_word(text, parameter) && (named || document.view->names(stop) != nullptr);
        const bool table = named && !token.empty() && text.find(token) != std::string_view::npos;
        if (document.relative != ctx.relative && (labels || table)) {
            views.push_back(document.view);
        }
    }
    Holders holds(*ctx.snap, facts.language);
    const auto family = [&languages = ctx.snap->languages()](std::string_view language) {
        return languages.family(analysis::resolve::program_of(language));
    };
    for (std::uint32_t f = 0; f < ctx.snap->files().size(); ++f) {
        if (stop.stop_requested()) {
            throw core::Cancelled("lsp rename", "stopped while callers were looked for",
                                  "none: the request was cancelled");
        }
        const auto& record = ctx.snap->files()[f];
        if (record->is_config() || record->path == ctx.relative || shown_otherwise(documents, f) ||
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
            // Its name may stand in a table that is made elsewhere.
            const auto token = table_token(facts.language);
            const bool calls = std::ranges::any_of(function.called, [&](const std::string& name) {
                return tells(function, name) && analysis::extract::may_have(words, name);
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
