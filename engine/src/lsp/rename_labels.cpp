#include "lsp/rename_labels.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/definitions_around.hpp"
#include "index/trusted_sites.hpp"
#include "lsp/locals.hpp"
#include "lsp/rename_callers.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::DefinitionsAround;
using analysis::extract::name_byte;
using analysis::extract::names_type;
using analysis::extract::Span;
using analysis::graph::EdgeKind;
using analysis::parse::LocalNames;

/// The function or method that `variable` is a parameter of, the type whose constructor its
/// head declares (Kotlin's `class Cart(size: Int)`), or kNone: a lambda's is not one of the
/// function around it.
std::uint32_t function_of(const FileFacts& facts, const DefinitionsAround& around_place,
                          const LocalNames& names, const LocalNames::Variable& variable) {
    auto innermost = around_place.at(static_cast<std::uint32_t>(variable.position));
    while (innermost != kNone && !analysis::extract::callable(facts.defs.kind[innermost]) &&
           !names_type(facts.defs.kind[innermost])) {
        innermost = facts.defs.parent[innermost];
    }
    if (innermost == kNone) {
        return kNone;
    }
    const auto scopes = names.index().scopes();
    const auto& around = scopes[scopes[variable.scope].parent];
    const auto range = facts.defs.range[innermost].bytes;
    // A lambda in the body of a class has the class around it, not what is around the class.
    const bool itself = names_type(facts.defs.kind[innermost]) && !around.file_scope &&
                        around.begin == range.begin && around.end == range.end;
    return !itself && around.begin <= range.begin && range.end <= around.end ? innermost : kNone;
}

/// What stands for a function without its name: `super(size: 1)`, C#'s `Cart c = new(size: 1)`,
/// Ruby's `cart_class.new(size: 1)`.
bool unnamed_call(std::string_view word) {
    constexpr std::array<std::string_view, 6> words{"new", "this", "super", "base", "self", "cls"};
    return std::ranges::find(words, word) != words.end();
}

bool constructs(const FileFacts& facts, std::uint32_t def) {
    const auto owner = facts.defs.parent[def];
    const auto name = facts.str(facts.defs.name[def]);
    return names_type(facts.defs.kind[def]) ||
           (owner != kNone && names_type(facts.defs.kind[owner]) &&
            (constructor_name(name) || name == facts.str(facts.defs.name[owner])));
}

Function function_named(const FileFacts& facts, const Local& local) {
    Function out;
    const DefinitionsAround around(facts.defs);
    out.def = function_of(facts, around, *local.names, local.meant());
    if (out.def == kNone) {
        return out;
    }
    const auto type_of = [&](std::uint32_t def) {
        return names_type(facts.defs.kind[def]) ? def : facts.defs.parent[def];
    };
    out.type = type_of(out.def);
    out.constructs = constructs(facts, out.def);
    out.called.emplace(facts.str(facts.defs.name[out.def]));
    if (out.constructs && out.type != kNone) {
        out.called.emplace(facts.str(facts.defs.name[out.type]));
    }
    const auto variables = local.names->variables();
    for (std::uint32_t v = 0; v < variables.size(); ++v) {
        if (v == local.variable || !variables[v].labelled ||
            bare_name(variables[v].name) != bare_name(local.meant().name)) {
            continue;
        }
        const auto other = function_of(facts, around, *local.names, variables[v]);
        if (other != kNone && other != out.def && type_of(other) == out.type &&
            ((constructs(facts, other) && out.constructs) ||
             facts.str(facts.defs.name[other]) == facts.str(facts.defs.name[out.def]))) {
            out.ambiguous = true;
        }
    }
    return out;
}

/// The types above and below `type`, by row: any of them may answer a call of its method.
std::set<Row> relatives(const indexer::IndexSnapshot& snap, Row type, bool above) {
    constexpr std::size_t most = 10'000;
    std::set<Row> seen{type};
    std::vector<Row> next{type};
    while (!next.empty() && seen.size() < most) {
        const auto node = snap.row_node(next.back());
        next.pop_back();
        const auto edges = above ? snap.graph().out(node) : snap.graph().in(node);
        for (const auto& edge : edges) {
            const Row row = snap.graph().ref(edge.node).row;
            const bool inherits = edge.kind == EdgeKind::extends ||
                                  edge.kind == EdgeKind::extends_candidate ||
                                  edge.kind == EdgeKind::implements;
            if (inherits && row != indexer::kNoIndex && seen.insert(row).second) {
                next.push_back(row);
            }
        }
    }
    seen.erase(type);
    return seen;
}

/// Fills in `function` what the index knows: who inherits its constructor, and whether a type
/// above or below has the method too, whose parameter keeps its name.
void ask_index(const Context& ctx, const DocView& view, Function& function,
               const std::stop_token& stop) {
    if (!ctx.snap || !ctx.file || function.type == kNone) {
        return;
    }
    const auto& t = ctx.snap->symbols();
    const FileFacts& facts = view.facts(stop);
    const Row type = indexed_row(*ctx.snap, *ctx.file, view, function.type, stop);
    if (type == kNoRow) {
        return;
    }
    const auto name = facts.str(facts.defs.name[function.def]);
    std::set<Row> with_own; // the types that declare one of its name
    for_same_name_rows(*ctx.snap, name, facts.language, [&](Row row) {
        with_own.insert(t.parent[row]);
        return true;
    });
    auto family = relatives(*ctx.snap, type, false);
    if (function.constructs) {
        const bool handed_down = constructor_name(name) && facts.language != "kotlin";
        for (const Row heir : family) {
            if (handed_down && !with_own.contains(heir)) {
                function.heirs.emplace(t.name(heir));
            }
        }
        return;
    }
    family.merge(relatives(*ctx.snap, type, true));
    function.ambiguous = function.ambiguous || std::ranges::any_of(family, [&](Row relative) {
                             return with_own.contains(relative);
                         });
}

/// The word of `text` that ends at `end`, blanks and `<T>` skipped.
std::optional<Span> word_before(std::string_view text, std::uint32_t end) {
    int depth = 0;
    while (end > 0 && (depth > 0 || text[end - 1] == ' ' || text[end - 1] == '>')) {
        depth += text[end - 1] == '>' ? 1 : text[end - 1] == '<' ? -1 : 0;
        --end;
    }
    auto begin = end;
    while (begin > 0 && name_byte(text[begin - 1])) {
        --begin;
    }
    return begin == end ? std::nullopt : std::optional(Span{begin, end});
}

/// The call around a label: where it starts, and the name it calls, `f` of `f(1, x=2)` and
/// `m` of `a.b().m(x: 1)`.
struct Call {
    std::uint32_t begin = 0;
    std::optional<Span> name;
};

std::optional<Call> call_around(std::string_view text, TSNode label) {
    for (TSNode node = ts_node_parent(label); !ts_node_is_null(node); node = ts_node_parent(node)) {
        const std::string_view type = ts_node_type(node);
        if (!type.ends_with("arguments") && !type.ends_with("argument_list")) {
            continue;
        }
        const auto list = ts_node_start_byte(node);
        TSNode whole = ts_node_parent(node); // Kotlin has a suffix node between them
        while (!ts_node_is_null(whole) && ts_node_start_byte(whole) == list) {
            whole = ts_node_parent(whole);
        }
        return Call{ts_node_is_null(whole) ? list : ts_node_start_byte(whole),
                    word_before(text, list)};
    }
    return std::nullopt;
}

bool spells_one(std::string_view code, const Names& names) {
    for (std::size_t i = 0; i < code.size();) {
        const auto begin = i;
        while (i < code.size() && name_byte(code[i])) {
            ++i;
        }
        if (i > begin && names.contains(code.substr(begin, i - begin))) {
            return true;
        }
        i = i == begin ? i + 1 : i;
    }
    return false;
}

/// Ruby's `area(w:)` hands on the variable `w` by the label of its name. LocalNames::labels() has
/// those with a value of their own.
std::vector<LocalNames::Name> short_labels(const DocView& view, const LocalNames& names) {
    std::vector<LocalNames::Name> out;
    if (view.language() == nullptr || view.language()->id() != "ruby") {
        return out;
    }
    const auto tree = view.tree();
    const std::string_view text = view.text();
    for (const auto& each : names.unsure()) {
        const auto end = each.position + static_cast<std::uint32_t>(each.name.size());
        const TSNode pair = ts_node_parent(ts_node_named_descendant_for_byte_range(
            ts_tree_root_node(tree.get()), each.position, end));
        if (!ts_node_is_null(pair) && std::string_view(ts_node_type(pair)) == "pair" &&
            std::string_view(ts_node_type(ts_node_parent(pair))) == "argument_list" &&
            text.substr(end).starts_with(':')) {
            out.push_back(each);
        }
    }
    return out;
}

/// The name at `at` is a variable of the file, not what a definition or an import calls so.
bool holds_a_value(const FileFacts& facts, const DeclaredNames& declared, const LocalNames& names,
                   std::uint32_t at) {
    const auto* use = names.at(at);
    if (use == nullptr || use->position != at || use->variable == LocalNames::kNoVariable) {
        return false;
    }
    const auto position = names.variables()[use->variable].position;
    const auto& defs = facts.defs;
    return !declared.imports(position) &&
           std::ranges::none_of(declared.at(position), [&](const auto& def) {
               return analysis::extract::callable(defs.kind[def.second]) ||
                      names_type(defs.kind[def.second]);
           });
}

/// spells_one() of the text from where a call begins to each of its labels, one after the other:
/// `Row(size=1).with(size=2).with(size=3)` is one call within another, and has ten thousand.
class SpelledBefore {
public:
    bool operator()(const DocView& view, std::uint32_t begin, std::uint32_t label,
                    const Names& called) {
        const std::string_view text = view.text();
        auto& [to, found] = read_.try_emplace({&view, begin}, begin, false).first->second;
        if (label < to) {
            return spells_one(text.substr(begin, label - begin), called);
        }
        found = found || spells_one(text.substr(to, label - to), called);
        to = label;
        return found;
    }

private:
    std::map<std::pair<const DocView*, std::uint32_t>, std::pair<std::uint32_t, bool>> read_;
};

enum class Meaning : std::uint8_t { own, another, unproven };

} // namespace

void label_edits(Service& service, Places& places, const Symbol& symbol, std::string_view new_name,
                 const std::stop_token& stop, std::vector<Edit>& edits) {
    const DocView& own = *symbol.view;
    const FileFacts& facts = own.facts(stop);
    const Local& local = local_of(symbol);
    const auto parameter = bare_name(local.meant().name);
    Function function = function_named(facts, local);
    if (function.def == kNone) {
        return; // a closure's: nobody calls it by a name
    }
    const Context ctx = context_of(service, own, stop);
    ask_index(ctx, own, function, stop);
    function.called =
        names_anywhere(service, ctx, facts.language, std::move(function.called), stop);

    std::optional<Holders> holds;
    if (ctx.snap && facts.language == "python") {
        holds.emplace(*ctx.snap, facts.language);
    }
    const auto is_own = [&](const Symbol& target) {
        const auto def = place(places, target, stop);
        return def && def->text.uri == own.uri() &&
               (def->name == facts.defs.name_range[function.def].bytes ||
                (function.constructs && function.type != kNone &&
                 def->name == facts.defs.name_range[function.type].bytes));
    };
    const auto on_trust = [&](const DocView& view, const Cursor& cursor) {
        const auto there = context_of(service, view, stop);
        return there.file && indexer::trusted_at(*there.snap, *there.file, view.text(), cursor.name,
                                                 cursor.begin);
    };
    // An edge speaks for a scope: beside `a.total(x=1)`, `b.total(x=1)` has both.
    const auto resolved = [&](const ViewPtr& view, std::uint32_t at) {
        const auto cursor = cursor_at(*view, view->facts(stop), at);
        const auto targets = cursor ? resolve(service, view, *cursor, stop) : std::vector<Symbol>{};
        const auto certain = std::ranges::all_of(targets, &Symbol::certain);
        if (!cursor || targets.empty() || !certain || on_trust(*view, *cursor) ||
            std::ranges::any_of(targets, is_own) != std::ranges::all_of(targets, is_own)) {
            return Meaning::unproven;
        }
        return is_own(targets.front()) ? Meaning::own : Meaning::another;
    };
    // `from till import run`, of a `run = open` there: a call of what that holds.
    const auto imports_a_value = [&](const ViewPtr& view, const LocalNames& names,
                                     std::uint32_t at) {
        const auto* use = names.at(at);
        if (use == nullptr || use->position != at || use->variable == LocalNames::kNoVariable ||
            !view->declared(stop).imports(names.variables()[use->variable].position)) {
            return false;
        }
        const auto cursor = cursor_at(*view, view->facts(stop), at);
        const auto targets = cursor ? resolve(service, view, *cursor, stop) : std::vector<Symbol>{};
        return std::ranges::any_of(targets, [&](const Symbol& target) {
            const auto def = place(places, target, stop);
            return def && def->facts != nullptr && def->def != kNone &&
                   !analysis::extract::callable(def->facts->defs.kind[def->def]) &&
                   !names_type(def->facts->defs.kind[def->def]);
        });
    };
    SpelledBefore spelled_before;
    const auto meaning = [&](const ViewPtr& view, const LocalNames& names, const Names& called,
                             const Call& call, std::uint32_t label) {
        const std::string_view text = view->text();
        const auto word_at = [&](Span span) {
            return text.substr(span.begin, span.end - span.begin);
        };
        const auto word = call.name ? word_at(*call.name) : std::string_view{};
        if (!call.name && !table_token(facts.language).empty()) {
            return Meaning::unproven; // `KINDS[name](size=1)`
        }
        if (called.contains(word)) {
            return resolved(view, call.name->begin);
        }
        if (function.constructs && word == "new" && call.name->begin > 0 &&
            text[call.name->begin - 1] == '.') { // Ruby's `Cart.new(size: 1)`
            const auto type = word_before(text, call.name->begin - 1);
            if (type && called.contains(word_at(*type))) {
                return resolved(view, type->begin);
            }
            const bool constant = type && text[type->begin] >= 'A' && text[type->begin] <= 'Z';
            return !constant || function.heirs.contains(word_at(*type)) ? Meaning::unproven
                                                                        : Meaning::another;
        }
        const bool may_be =
            (function.constructs && unnamed_call(word)) ||
            (function.type != kNone && word == "super") || function.heirs.contains(word) ||
            // `kind(size=1)` of a parameter `kind`. A delegate, a closure and a
            // lambda have labels of their own, or none.
            (call.name && !table_token(facts.language).empty() &&
             (holds_a_value(view->facts(stop), view->declared(stop), names, call.name->begin) ||
              imports_a_value(view, names, call.name->begin))) ||
            // `self.form_class(size=1)`
            (call.name && holds && call.name->begin > 0 && text[call.name->begin - 1] == '.' &&
             (*holds)(word)) ||
            // `partial(total, items=all)`, `total.delay(items=all)`
            spelled_before(*view, call.begin, label, called);
        return may_be ? Meaning::unproven : Meaning::another;
    };

    std::vector<ViewPtr> views{symbol.view};
    for (ViewPtr& caller : callers(service, ctx, facts, function, parameter, stop)) {
        views.push_back(std::move(caller));
    }
    std::vector<std::string> unproven;
    for (const ViewPtr& view : views) {
        const auto* names = view->names(stop);
        if (names == nullptr) {
            // A template, or a file too large for its scopes: it has both words.
            const auto at = view->text().find(parameter);
            unproven.push_back(line_in(
                places.doc(view), at == std::string::npos ? 0 : static_cast<std::uint32_t>(at)));
            continue;
        }
        const auto called = names_here(view->facts(stop), function.called);
        const auto tree = view->tree();
        auto labels = std::vector(names->labels().begin(), names->labels().end());
        const auto valued = labels.size();
        std::ranges::copy(short_labels(*view, *names), std::back_inserter(labels));
        for (std::size_t l = 0; l < labels.size(); ++l) {
            const auto& label = labels[l];
            const auto name = bare_name(label.name);
            if (name != parameter) {
                continue;
            }
            const auto end = label.position + static_cast<std::uint32_t>(label.name.size());
            const auto call =
                call_around(view->text(), ts_node_named_descendant_for_byte_range(
                                              ts_tree_root_node(tree.get()), label.position, end));
            if (!call) {
                continue;
            }
            const auto means = meaning(view, *names, called, *call, label.position);
            if (means == Meaning::unproven || (means == Meaning::own && function.ambiguous)) {
                unproven.push_back(line_in(places.doc(view), label.position));
            } else if (means == Meaning::own && l >= valued) {
                edits.push_back({places.doc(view),
                                 {label.position, end + 1}, // with the colon
                                 std::string(new_name) + ": " + std::string(name)});
            } else if (means == Meaning::own) {
                const auto sigil = label.name.substr(0, label.name.size() - name.size());
                edits.push_back({places.doc(view),
                                 {label.position, end},
                                 std::string(sigil).append(bare_name(new_name))});
            }
        }
    }
    for (const ViewPtr& view : views) {
        const auto* names = view->names(stop);
        const auto called = names_here(view->facts(stop), function.called);
        const auto given =
            names == nullptr ? std::vector<std::uint32_t>{} : tables_given(*view, facts.language);
        for (const auto at : given) {
            const auto tree = view->tree();
            const auto call = call_around(
                view->text(),
                ts_node_named_descendant_for_byte_range(ts_tree_root_node(tree.get()), at, at + 1));
            if (call && meaning(view, *names, called, *call, at) != Meaning::another) {
                unproven.push_back(line_in(places.doc(view), at));
            }
        }
    }
    if (!unproven.empty()) {
        refuse_local("rename of `" + std::string(local.meant().name) +
                         "` refused: calls name the parameter, or hand on a table that may, and it "
                         "is not proven that they are of this function alone (" +
                         first_ten(unproven) + "); nothing was changed",
                     "edit those calls by hand");
    }
}

} // namespace ulsp::lsp::detail
