#include "lsp/rename_labels.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/resolve/family.hpp"
#include "lsp/type_imports.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::name_byte;
using analysis::extract::names_type;
using analysis::extract::Span;
using analysis::graph::EdgeKind;
using analysis::parse::LocalNames;

using Names = std::set<std::string, std::less<>>;

/// The function or method that `variable` is a parameter of, the type whose constructor its
/// head declares (Kotlin's `class Cart(size: Int)`), or kNone: a lambda's is not one of the
/// function around it.
std::uint32_t function_of(const FileFacts& facts, const LocalNames& names,
                          const LocalNames::Variable& variable) {
    std::uint32_t innermost = kNone;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        const auto range = facts.defs.range[d].bytes;
        const auto kind = facts.defs.kind[d];
        if ((analysis::extract::callable(kind) || names_type(kind)) &&
            range.begin <= variable.position && variable.position < range.end) {
            innermost = d;
        }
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

/// What a language calls a function that makes an object.
bool constructor_name(std::string_view name) {
    constexpr std::array<std::string_view, 6> names{"__init__",    "__new__",     "initialize",
                                                    "constructor", "__construct", "init"};
    return std::ranges::find(names, name) != names.end();
}

/// What stands for a function without its name: `super(size: 1)`, C#'s `Cart c = new(size: 1)`,
/// Ruby's `cart_class.new(size: 1)`.
bool unnamed_call(std::string_view word) {
    constexpr std::array<std::string_view, 6> words{"new", "this", "super", "base", "self", "cls"};
    return std::ranges::find(words, word) != words.end();
}

/// What a rename asks of the function whose parameter it renames.
struct Function {
    std::uint32_t def = kNone;
    std::uint32_t type = kNone; // the one it is declared in, or makes
    bool constructs = false;
    Names called;           // what a call of it can be written with
    Names heirs;            // the types that have its constructor of theirs
    bool ambiguous = false; // another function of its name takes a parameter of this one's
};

bool constructs(const FileFacts& facts, std::uint32_t def) {
    const auto owner = facts.defs.parent[def];
    const auto name = facts.str(facts.defs.name[def]);
    return names_type(facts.defs.kind[def]) ||
           (owner != kNone && names_type(facts.defs.kind[owner]) &&
            (constructor_name(name) || name == facts.str(facts.defs.name[owner])));
}

Function function_named(const FileFacts& facts, const Local& local) {
    Function out;
    out.def = function_of(facts, *local.names, local.meant());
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
        const auto other = function_of(facts, *local.names, variables[v]);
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
void ask_index(const Context& ctx, const FileFacts& facts, Function& function) {
    if (!ctx.snap || !ctx.file || function.type == kNone) {
        return;
    }
    const auto& t = ctx.snap->symbols();
    const Row type = indexed_row(*ctx.snap, *ctx.file, facts, function.type);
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

/// `called`, and what this file imports one of them as: `from cart import total as sum`.
Names names_here(const FileFacts& facts, const Names& called) {
    Names out = called;
    const auto& imports = facts.imports;
    for (std::size_t k = 0; k < imports.exported_names.size() && k < imports.bound_names.size();
         ++k) {
        if (called.contains(facts.str(imports.exported_names[k]))) {
            out.emplace(facts.str(imports.bound_names[k]));
        }
    }
    out.erase("");
    return out;
}

/// What hands on a table, whose keys are labels: `total(**opts)`, PHP's `total(...$opts)`.
std::string_view table_token(std::string_view language) {
    const auto speech = analysis::resolve::program_of(language);
    return speech == "python" || speech == "ruby" ? "**" : speech == "php" ? "..." : "";
}

/// Where `view` hands on a table as arguments of a call.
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

/// Python: the same, `kind(size=1)`, told by the facts: the label is of no call that they know.
bool labels_a_value(const FileFacts& facts, std::string_view parameter) {
    const auto& refs = facts.refs;
    for (std::size_t k = 0; k < refs.keyword_labels.size(); ++k) {
        if (refs.keyword_calls[k] == kNone &&
            facts.str(refs.name[refs.keyword_labels[k]]) == parameter) {
            return true;
        }
    }
    return false;
}

/// The files that may call `function` and name `parameter`, by the words of their code: an
/// edge to the function is only there where the index placed the call.
std::vector<ViewPtr> callers(Service& service, const Context& ctx, const FileFacts& facts,
                             const Function& function, std::string_view parameter) {
    std::vector<ViewPtr> views;
    if (!ctx.snap) {
        return views;
    }
    const auto family = [](std::string_view language) {
        return analysis::resolve::family(analysis::resolve::program_of(language));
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
                            labels_a_value(*extracted.full(), parameter));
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

/// The name at `at` is a variable of the file, not what a definition or an import calls so.
bool holds_a_value(const FileFacts& facts, const LocalNames& names, std::uint32_t at) {
    const auto* use = names.at(at);
    if (use == nullptr || use->position != at || use->variable == LocalNames::kNoVariable) {
        return false;
    }
    const auto declared = names.variables()[use->variable].position;
    const auto covers = [&](Span span) { return span.begin <= declared && declared < span.end; };
    return std::ranges::none_of(facts.defs.name_range,
                                [&](const auto& range) { return covers(range.bytes); }) &&
           std::ranges::none_of(facts.imports.range,
                                [&](const auto& range) { return covers(range.bytes); });
}

enum class Meaning : std::uint8_t { own, another, unproven };

} // namespace

void label_edits(Service& service, Places& places, const Symbol& symbol, std::string_view new_name,
                 const std::stop_token& stop, std::vector<Edit>& edits) {
    const DocView& own = *symbol.view;
    const FileFacts& facts = own.facts(stop);
    const auto parameter = bare_name(symbol.local->meant().name);
    Function function = function_named(facts, *symbol.local);
    if (function.def == kNone) {
        return; // a closure's: nobody calls it by a name
    }
    const Context ctx = context_of(service, own, stop);
    ask_index(ctx, facts, function);

    const auto is_own = [&](const Symbol& target) {
        const auto def = place(places, target, stop);
        return def && def->text.uri == own.uri() &&
               (def->name == facts.defs.name_range[function.def].bytes ||
                (function.constructs && function.type != kNone &&
                 def->name == facts.defs.name_range[function.type].bytes));
    };
    // An edge speaks for a scope: beside `a.total(x=1)`, `b.total(x=1)` has both.
    const auto resolved = [&](const ViewPtr& view, std::uint32_t at) {
        const auto cursor = cursor_at(*view, view->facts(stop), at);
        const auto targets = cursor ? resolve(service, view, *cursor, stop) : std::vector<Symbol>{};
        const auto certain = std::ranges::all_of(targets, &Symbol::certain);
        if (targets.empty() || !certain ||
            std::ranges::any_of(targets, is_own) != std::ranges::all_of(targets, is_own)) {
            return Meaning::unproven;
        }
        return is_own(targets.front()) ? Meaning::own : Meaning::another;
    };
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
            // `kind(size=1)` of a parameter `kind`
            (call.name && holds_a_value(view->facts(stop), names, call.name->begin)) ||
            // `partial(total, items=all)`, `total.delay(items=all)`
            spells_one(text.substr(call.begin, label - call.begin), called);
        return may_be ? Meaning::unproven : Meaning::another;
    };

    std::vector<ViewPtr> views = callers(service, ctx, facts, function, parameter);
    views.insert(views.begin(), symbol.view);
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
        for (const auto& label : names->labels()) {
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
        const auto tables =
            names == nullptr ? std::vector<std::uint32_t>{} : tables_given(*view, facts.language);
        for (const auto at : tables) {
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
        refuse_local("rename of `" + std::string(symbol.local->meant().name) +
                         "` refused: calls name the parameter, or hand on a table that may, and it "
                         "is not proven that they are of this function alone (" +
                         first_ten(unproven) + "); nothing was changed",
                     "edit those calls by hand");
    }
}

} // namespace ulsp::lsp::detail
