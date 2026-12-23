#include "lsp/rename_local.hpp"

#include "analysis/resolve/family.hpp"
#include "engine/core/error.hpp"
#include "engine/index/reference_sites.hpp"
#include "lsp/features.hpp"
#include "lsp/owners.hpp"
#include "lsp/type_imports.hpp"

#include <algorithm>
#include <cctype>
#include <set>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::DefKind;
using analysis::extract::Span;
using analysis::parse::LocalNames;

[[noreturn]] void refuse(std::string problem, std::string fix) {
    throw rpc::RpcError(rpc::ErrorCode::request_failed, "lsp rename", std::move(problem),
                        std::move(fix));
}

/// The variable that `symbol` is.
const Local& local_of(const Symbol& symbol) {
    if (!symbol.local) {
        throw core::InvariantError("lsp::rename_local",
                                   "'" + symbol.name + "' is no local variable",
                                   "rename it through the index (lsp/rename.cpp)");
    }
    return *symbol.local;
}

std::string line_of(const Places::Text& text, std::uint32_t offset) {
    const auto at = text.locator->position(offset, text::PositionEncoding::utf8);
    return text.uri + ":" + std::to_string(at.line + 1);
}

/// `places` as a refusal lists them, the first ten.
std::string listed(const std::vector<std::string>& places) {
    std::string out;
    for (std::size_t i = 0; i < places.size() && i < 10; ++i) {
        out += (i == 0 ? "" : ", ") + places[i];
    }
    return out + (places.size() > 10 ? ", ..." : "");
}

/// `$total` -> `total`: how a string or a label spells a PHP variable.
std::string_view bare(std::string_view name) {
    return name.starts_with('$') ? name.substr(1) : name;
}

/// A use of the text before the edits, found in the text after them.
struct Moved {
    std::uint32_t before = 0;
    std::uint32_t after = 0;
};

/// The function or method that `local` is a parameter of, or kNone: a lambda's is
/// not one of the function around it.
std::uint32_t function_of(const FileFacts& facts, const Local& local) {
    const auto position = local.meant().position;
    std::uint32_t innermost = kNone;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        const auto range = facts.defs.range[d].bytes;
        if (analysis::extract::callable(facts.defs.kind[d]) && range.begin <= position &&
            position < range.end) {
            innermost = d;
        }
    }
    if (innermost == kNone) {
        return kNone;
    }
    const auto scopes = local.names->index().scopes();
    const auto& around = scopes[scopes[local.meant().scope].parent];
    const auto range = facts.defs.range[innermost].bytes;
    return around.begin <= range.begin && range.end <= around.end ? innermost : kNone;
}

/// The name the call around the label at `label` calls, where it ends: `f` of
/// `f(1, x=2)`, `m` of `a.b().m(x: 1)`.
std::optional<Span> callee(const DocView& view, TSNode label) {
    for (TSNode node = ts_node_parent(label); !ts_node_is_null(node); node = ts_node_parent(node)) {
        const std::string_view type = ts_node_type(node);
        if (!type.ends_with("arguments") && !type.ends_with("argument_list")) {
            continue;
        }
        // The word right before the list: `f(`, `f<T>(` and `f (` alike.
        const std::string_view text = view.text();
        auto end = ts_node_start_byte(node);
        int depth = 0;
        while (end > 0 && (depth > 0 || text[end - 1] == ' ' || text[end - 1] == '>')) {
            depth += text[end - 1] == '>' ? 1 : text[end - 1] == '<' ? -1 : 0;
            --end;
        }
        auto begin = end;
        while (begin > 0 &&
               (std::isalnum(static_cast<unsigned char>(text[begin - 1])) != 0 ||
                text[begin - 1] == '_' || static_cast<unsigned char>(text[begin - 1]) >= 0x80U)) {
            --begin;
        }
        return begin == end ? std::nullopt : std::optional(Span{begin, end});
    }
    return std::nullopt;
}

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
        const TSNode type = ts_node_child_by_field_name(node, "type", 4);
        const TSNode body = ts_node_child_by_field_name(node, "body", 4);
        if (ts_node_is_null(type) || ts_node_is_null(body)) {
            continue;
        }
        const auto owner =
            owners.named(analysis::parse::node_text(type, view.text()), owners.here());
        return owner && std::ranges::any_of(owners.members(*owner), [&](const Declared& member) {
                   return member.name() == name.name;
               });
    }
    return false;
}

/// The other files of the index with a call of one of `called`: those with an
/// edge to a definition of the name, proven or a guess. Past the cap on guesses
/// (ADR 0010) no edge says so: then each file's own references do.
std::set<std::string> callers(const Context& ctx, const FileFacts& facts,
                              const std::set<std::string, std::less<>>& called) {
    std::set<std::string> paths;
    if (!ctx.snap) {
        return paths;
    }
    const auto& files = ctx.snap->files();
    const auto family = analysis::resolve::family(facts.language);
    for (const std::string& name : called) {
        std::size_t rows = 0;
        for_same_name_rows(*ctx.snap, name, facts.language, [&](Row row) {
            for (const auto& edge : ctx.snap->graph().in(ctx.snap->row_node(row))) {
                if (indexer::is_dependency(edge.kind)) {
                    paths.insert(files[ctx.snap->graph().ref(edge.node).file]->path);
                }
            }
            return ++rows <= analysis::resolve::kCandidateCap;
        });
        if (rows <= analysis::resolve::kCandidateCap) {
            continue;
        }
        for (const auto& record : files) {
            if (record->is_config() ||
                analysis::resolve::family(record->extracted->summary().language) != family) {
                continue;
            }
            const auto& there = record->extracted->facts();
            if (std::ranges::any_of(there.refs.name, [&](analysis::extract::StrRef ref) {
                    return there.str(ref) == name;
                })) {
                paths.insert(record->path);
            }
        }
    }
    paths.erase(ctx.relative);
    return paths;
}

/// The calls that name the parameter (`total(items=all)`), of every file that
/// calls its function: edited where the call is proven to be of that function, and
/// a refusal where it may be.
void label_edits(Service& service, Places& places, const Symbol& symbol, std::string_view new_name,
                 const std::stop_token& stop, std::vector<Edit>& edits) {
    const DocView& own = *symbol.view;
    const FileFacts& facts = own.facts(stop);
    const auto parameter = bare(symbol.local->meant().name);
    const auto function = function_of(facts, *symbol.local);
    if (function == kNone) {
        return; // a closure's: nobody calls it by a name
    }
    // `Cart(size=1)` calls `Cart.__init__`: a constructor goes by its class's name.
    std::set<std::string, std::less<>> called{std::string(facts.str(facts.defs.name[function]))};
    if (const auto owner = facts.defs.parent[function]; owner != kNone) {
        called.emplace(facts.str(facts.defs.name[owner]));
    }
    std::vector<ViewPtr> views{symbol.view};
    const Context ctx = context_of(service, own, stop);
    for (const std::string& path : callers(ctx, facts, called)) {
        if (auto view = source_view(service, ctx, path)) {
            views.push_back(std::move(view));
        }
    }
    std::vector<std::string> unproven;
    for (const ViewPtr& view : views) {
        const auto* names = view->names(stop);
        if (names == nullptr) {
            continue;
        }
        const auto tree = view->tree();
        for (const auto& label : names->labels()) {
            if (bare(label.name) != parameter) {
                continue;
            }
            const auto end = label.position + static_cast<std::uint32_t>(label.name.size());
            const auto at = callee(*view, ts_node_named_descendant_for_byte_range(
                                              ts_tree_root_node(tree.get()), label.position, end));
            if (!at || !called.contains(
                           std::string_view(view->text()).substr(at->begin, at->end - at->begin))) {
                continue;
            }
            const auto cursor = cursor_at(*view, view->facts(stop), at->begin);
            const auto targets =
                cursor ? resolve(service, view, *cursor, stop) : std::vector<Symbol>{};
            const auto is_own = [&](const Symbol& target) {
                const auto def = place(places, target, stop);
                return def && def->text.uri == own.uri() &&
                       (def->name == facts.defs.name_range[function].bytes ||
                        (facts.defs.parent[function] != kNone &&
                         def->name == facts.defs.name_range[facts.defs.parent[function]].bytes));
            };
            if (targets.empty() || !targets.front().certain) {
                unproven.push_back(line_of(places.doc(view), label.position));
            } else if (is_own(targets.front())) {
                edits.push_back(
                    {places.doc(view),
                     {label.position, end},
                     std::string(label.name.starts_with('$') ? new_name : bare(new_name))});
            }
        }
    }
    if (!unproven.empty()) {
        refuse("rename of `" + std::string(symbol.local->meant().name) +
                   "` refused: calls name the parameter, and it is not proven that they are of "
                   "this function (" +
                   listed(unproven) + "); nothing was changed",
               "edit those calls by hand");
    }
}

} // namespace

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
        refuse("\"" + std::string(new_name) +
                   "\" is no name here: the file would no longer parse; nothing was changed",
               "choose a name the language allows for a variable");
    }
    const LocalNames* renamed = renamed_view->names(stop);
    if (renamed == nullptr) {
        refuse("the file is too large to check what \"" + std::string(new_name) +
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
            changed.push_back(line_of(text, use.position));
        }
    }
    if (!changed.empty()) {
        refuse("rename refused: \"" + std::string(new_name) +
                   "\" already means something else in that scope (" + listed(changed) +
                   "); nothing was changed",
               "choose a name that nothing there has");
    }
}

void check_local_rename(Service& service, const Symbol& symbol, const std::stop_token& stop) {
    const Local& local = local_of(symbol);
    const auto& variable = local.meant();
    const std::string name(variable.name);
    if (variable.member) {
        refuse("rename of `" + name + "` refused: it names a member too, which other files may use",
               "rename the member itself, or the parameter and its uses by hand");
    }
    // `closed` on the whole file: what it binds, no other file sees.
    if (variable.file_scope &&
        std::ranges::none_of(local.names->index().scopes(),
                             [](const auto& s) { return s.file_scope && s.closed; })) {
        refuse("rename of `" + name +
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
        if (u.position < scope.begin || u.position >= scope.end || bare(u.name) != bare(name) ||
            itself) {
            continue;
        }
        if (!owners) {
            owners.emplace(service, symbol.view, stop);
        }
        if (!key_of_a_member(*owners, *symbol.view, u)) {
            const auto line = std::ranges::count(text.substr(0, u.position), '\n') + 1;
            unsure.push_back(symbol.view->uri() + ":" + std::to_string(line));
        }
    }
    if (!unsure.empty()) {
        refuse("rename of `" + name +
                   "` refused: these may mean it or something else of the name (" + listed(unsure) +
                   "); nothing was changed",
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
