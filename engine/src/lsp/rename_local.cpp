#include "lsp/rename_local.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/node_parts.hpp"
#include "engine/core/error.hpp"
#include "index/called_variables.hpp"
#include "lsp/features.hpp"
#include "lsp/owners.hpp"
#include "lsp/rename_labels.hpp"
#include "lsp/rename_macros.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::Span;
using analysis::parse::LocalNames;

/// A use of the text before the edits, found in the text after them.
struct Moved {
    std::uint32_t before = 0;
    std::uint32_t after = 0;
};

/// Whether the key `name` of a literal is a member of the literal's type: `total` of
/// Go's `sizes{total: 1}`, where `sizes` is a struct that has one.
bool key_of_a_member(Owners& owners, const DocView& view, const LocalNames::Name& name) {
    const auto tree = view.tree();
    const auto end = name.position + static_cast<std::uint32_t>(name.name.size());
    TSNode node =
        ts_node_named_descendant_for_byte_range(ts_tree_root_node(tree.get()), name.position, end);
    if (ts_node_start_byte(node) != name.position || ts_node_end_byte(node) != end) {
        return false; // in a string
    }
    for (; !ts_node_is_null(node); node = ts_node_parent(node)) {
        if (std::string_view(ts_node_type(node)) != "composite_literal") {
            continue;
        }
        const TSNode type = analysis::parse::field(node, "type");
        const auto owner =
            owners.named(analysis::parse::node_text(type, view.text()), owners.here());
        return owner && std::ranges::any_of(owners.members(*owner), [&](const Declared& member) {
                   return member.name() == name.name;
               });
    }
    return false;
}

} // namespace

const Local& local_of(const Symbol& symbol) {
    if (!symbol.local) {
        throw core::InvariantError("lsp::rename_local",
                                   "'" + symbol.name + "' is no local variable",
                                   "rename it through the index (lsp/rename.cpp)");
    }
    return *symbol.local;
}

void refuse_local(std::string problem, std::string fix) {
    throw rpc::RpcError(rpc::ErrorCode::request_failed, "lsp rename", std::move(problem),
                        std::move(fix));
}

std::string line_in(const Places::Text& text, std::uint32_t offset) {
    const auto at = text.locator->position(offset, text::PositionEncoding::utf8);
    return text.uri + ":" + std::to_string(at.line + 1);
}

std::string first_ten(const std::vector<std::string>& places) {
    std::string out;
    for (std::size_t i = 0; i < places.size() && i < 10; ++i) {
        out += (i == 0 ? "" : ", ") + places[i];
    }
    return out + (places.size() > 10 ? ", ..." : "");
}

std::string_view bare_name(std::string_view name) {
    return name.starts_with('$') || name.starts_with(':') ? name.substr(1) : name;
}

Written written(std::string_view form, std::string_view old_name, std::string_view new_name) {
    if (form.empty()) {
        return {std::string(new_name), 0};
    }
    Written out;
    while (!form.empty()) {
        if (form.starts_with("{old}")) {
            out.text += old_name;
            form.remove_prefix(5);
        } else if (form.starts_with("{new}")) {
            out.name_at = static_cast<std::uint32_t>(out.text.size());
            out.text += new_name;
            form.remove_prefix(5);
        } else {
            out.text += form.front();
            form.remove_prefix(1);
        }
    }
    return out;
}

void check_scopes(const Local& local, const Places::Text& text, std::string_view new_name,
                  const std::stop_token& stop) {
    const DocView& view = *local.view;
    const LocalNames& names = *local.names;
    const std::string_view before = view.text();
    std::string after;
    std::vector<Moved> moved; // by position, as `uses()` is
    std::uint32_t copied = 0;
    for (const auto& use : names.uses()) {
        after += before.substr(copied, use.position - copied);
        copied = use.position;
        auto at = static_cast<std::uint32_t>(after.size());
        if (use.variable == local.variable) {
            const Written now = written(use.rename, use.name, new_name);
            at += now.name_at;
            after += now.text;
            copied = use.end();
        }
        moved.push_back({use.position, at});
    }
    after += before.substr(copied);

    const ViewPtr renamed_view = edited(view, std::move(after), stop);
    if (syntax_errors(*renamed_view).size() > syntax_errors(view).size()) {
        refuse_local("\"" + std::string(new_name) +
                         "\" is no name here: the file would no longer parse; nothing was changed",
                     "choose a name the language allows for a variable");
    }
    const LocalNames* renamed = renamed_view->names(stop);
    if (renamed == nullptr) {
        refuse_local("the file is too large to check what \"" + std::string(new_name) +
                         "\" would mean in it; nothing was changed",
                     "edit its uses by hand");
    }
    // Where each declaration went, so that a use can be asked for the same one.
    const auto position_after = [&](std::uint32_t position) {
        const auto m = std::ranges::lower_bound(moved, position, {}, &Moved::before);
        return m != moved.end() && m->before == position ? m->after : UINT32_MAX;
    };
    std::vector<std::string> changed;
    for (std::size_t i = 0; i < moved.size(); ++i) {
        const auto& use = names.uses()[i];
        const auto* now = renamed->at(moved[i].after);
        const bool was_local = use.variable != LocalNames::kNoVariable;
        const bool is_local = now != nullptr && now->variable != LocalNames::kNoVariable;
        const auto was = was_local ? position_after(names.variables()[use.variable].position) : 0;
        const auto is = is_local ? renamed->variables()[now->variable].position : 0;
        if (was_local != is_local || was != is) {
            changed.push_back(line_in(text, use.position));
        }
    }
    if (!changed.empty()) {
        refuse_local("rename refused: \"" + std::string(new_name) +
                         "\" already means something else in that scope (" + first_ten(changed) +
                         "); nothing was changed",
                     "choose a name that nothing there has");
    }
}

std::optional<std::set<std::uint32_t>> in_the_way(const DocView& view,
                                                  const std::vector<std::uint32_t>& sites,
                                                  std::string_view name, bool all_see, bool runs,
                                                  const std::stop_token& stop) {
    const LocalNames* names = view.names(stop);
    if (names == nullptr) {
        return std::nullopt;
    }
    const auto& variables = names->variables();
    const auto language = view.language()->id();
    constexpr std::array<std::string_view, 7> two{"bash", "elixir", "java",      "perl",
                                                  "php",  "ruby",   "powershell"};
    const bool apart =
        std::ranges::find(two, language) != two.end(); // what runs has names of its own
    const auto called = [&](const LocalNames::Use& use) {
        return indexer::begins_arguments(std::string_view(view.text()).substr(use.end()), language);
    };
    std::set<std::uint32_t> out;
    std::set<std::uint32_t> own; // what an import binds it to here
    for (const auto begin : sites) {
        const auto* use = names->at(begin);
        if (use == nullptr || use->position != begin) {
            continue; // a member of something: `till.total`
        }
        const bool bound = use->variable != LocalNames::kNoVariable;
        if (bound) {
            own.insert(use->variable);
        }
        all_see = all_see || !bound;
        bool nearer = true;
        for (const auto each : names->visible(begin)) {
            const auto& other = variables[each];
            nearer = nearer && !(bound && each == use->variable);
            if (other.name == name && !(apart && runs && called(*use)) &&
                (nearer || other.scope == variables[use->variable].scope)) {
                out.insert(other.position);
            }
        }
    }
    for (const auto& use : names->uses()) {
        if (use.name != name || (apart && called(use) != runs)) {
            continue;
        }
        const auto seen = names->visible(use.position);
        const auto at = std::ranges::find(seen, use.variable); // no variable: behind them all
        if ((all_see && at == seen.end()) ||
            std::ranges::any_of(seen.begin(), at,
                                [&](std::uint32_t each) { return own.contains(each); })) {
            out.insert(use.position);
        }
    }
    return out;
}

void check_local_rename(Service& service, const Symbol& symbol, const std::stop_token& stop) {
    const Local& local = local_of(symbol);
    const auto& variable = local.meant();
    const std::string name(variable.name);
    if (variable.member) {
        refuse_local("rename of `" + name +
                         "` refused: it names a member too, which other files may use",
                     "rename the member itself, or the parameter and its uses by hand");
    }
    const auto& facts = symbol.view->facts(stop);
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (facts.refs.range[r].bytes.begin == local.declaration().begin &&
            facts.str(facts.refs.receiver[r]) == analysis::extract::kProvided) {
            refuse_local("rename of `" + name +
                             "` refused: a framework fills this parameter by its name",
                         "rename the function that provides it");
        }
    }
    // `closed` on the whole file: what it binds, no other file sees.
    if (variable.file_scope &&
        std::ranges::none_of(local.names->index().scopes(),
                             [](const auto& s) { return s.file_scope && s.closed; })) {
        refuse_local("rename of `" + name +
                         "` refused: it is a name of the whole file, which other files "
                         "may use",
                     "edit its uses by hand");
    }
    // A place that may use it, in its scope.
    const auto& scope = local.names->index().scopes()[variable.scope];
    const auto text = std::string_view(symbol.view->text());
    std::vector<std::string> unsure;
    std::optional<Owners> owners;
    for (const auto& u : local.names->unsure()) {
        const auto* use = local.names->at(u.position);
        const bool itself =
            use != nullptr && use->position == u.position && use->variable == local.variable;
        if (u.position < scope.begin || u.position >= scope.end ||
            bare_name(u.name) != bare_name(name) || itself) {
            continue;
        }
        if (!owners) {
            owners.emplace(service, symbol.view, context_of(service, *symbol.view, stop), stop);
        }
        if (!key_of_a_member(*owners, *symbol.view, u)) {
            const auto line = std::ranges::count(text.substr(0, u.position), '\n') + 1;
            unsure.push_back(symbol.view->uri() + ":" + std::to_string(line));
        }
    }
    std::ranges::move(macros_naming(service, symbol, stop), std::back_inserter(unsure));
    if (!unsure.empty()) {
        refuse_local("rename of `" + name +
                         "` refused: these may mean it or something else of the name (" +
                         first_ten(unsure) + "); nothing was changed",
                     "edit those places by hand first");
    }
}

std::vector<Edit> rename_local(Service& service, Places& places, const Symbol& symbol,
                               std::string_view new_name, const std::stop_token& stop) {
    check_local_rename(service, symbol, stop);
    const Local& local = local_of(symbol);
    // `total` for `$total`: the sigil is no part of the name.
    const std::string named =
        (local.meant().name.starts_with('$') && !new_name.starts_with('$') ? "$" : "") +
        std::string(new_name);
    const auto text = places.doc(symbol.view);
    std::vector<Edit> edits;
    for (const auto* use : local.uses()) {
        edits.push_back(
            {text, {use->position, use->end()}, written(use->rename, use->name, named).text});
    }
    check_scopes(local, text, named, stop);
    if (local.meant().labelled) {
        label_edits(service, places, symbol, named, stop, edits);
    }
    return edits;
}

} // namespace ulsp::lsp::detail
