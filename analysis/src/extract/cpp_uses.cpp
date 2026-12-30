#include "cpp_uses.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "collector_nodes.hpp"
#include "cpp_declarators.hpp"
#include "cpp_macro_use.hpp"
#include "cpp_types.hpp"
#include "refs_rows.hpp"
#include "text_scan.hpp"

#include <algorithm>
#include <numeric>
#include <span>
#include <type_traits>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

/// `expression` with one more step (cpp_types.hpp); unknown stays unknown, and is what
/// becomes of a path nobody writes.
std::string then(std::string expression, std::string_view step) {
    constexpr std::size_t longest = 400;
    if (expression.empty() || expression.size() > longest) {
        return {};
    }
    expression += ' ';
    expression += step;
    return expression;
}

/// Follows `on` through the designators of `pair`, `.a[1].b` of `{.a[1].b = 0}`.
/// `field(name, on)`: each name, and what it is a member of; false ends it.
template <class Fn>
std::string designated(TSNode pair, std::string on, std::string_view source, Fn&& field) {
    for (const TSNode child : parse::named_children(pair)) {
        const auto kind = type_of(child);
        if (kind == "field_designator") {
            const auto name = ts_node_named_child(child, 0);
            if (ts_node_is_null(name) || !field(name, on)) {
                return {};
            }
            on = then(std::move(on), "." + std::string(parse::node_text(name, source)));
        } else if (kind.ends_with("_designator")) {
            on = then(std::move(on), "[]");
        } else if (kind != "comment") {
            break; // the value
        }
    }
    return on;
}

/// What an `initializer_list` makes a value of, as an expression of
/// cpp_types.hpp; empty when the syntax around it does not say (an argument).
class Initialized {
public:
    /// `function`: the function or lambda around it, null in none.
    Initialized(std::string_view source, Tags tags, TSNode function)
        : source_(source), tags_(tags), function_(function) {}

    std::string of(TSNode list, int depth = 0) const {
        constexpr int max_depth = 8;
        const auto up = parse::parent_of(list);
        if (ts_node_is_null(up) || depth > max_depth) {
            return {};
        }
        const auto kind = type_of(up);
        if (kind == "compound_literal_expression" || kind == "new_expression") {
            const auto type = cpp_type_text(text(field_of(up, Field::type)), tags_);
            return type.empty() ? type : type + "{}";
        }
        if (kind == "initializer_list") {
            return then(of(up, depth + 1), "[]");
        }
        if (kind == "initializer_pair") {
            return designated(up, of(parse::parent_of(up), depth + 1), source_,
                              [](TSNode, const std::string& on) { return !on.empty(); });
        }
        if (kind == "init_declarator") {
            return declared(up);
        }
        if (kind == "field_declaration") {
            return cpp_declared(field_of(up, Field::type), field_of(up, Field::declarator), source_,
                                tags_)
                .type;
        }
        if (kind == "field_initializer") {
            const auto name = ts_node_named_child(up, 0);
            return type_of(name) == "field_identifier" ? "this * ." + std::string(text(name))
                                                       : std::string{};
        }
        if (kind == "assignment_expression") {
            return cpp_expression(field_of(up, Field::left), source_);
        }
        return kind == "return_statement" ? returned() : std::string{};
    }

private:
    std::string_view text(TSNode node) const {
        return ts_node_is_null(node) ? std::string_view{} : parse::node_text(node, source_);
    }

    std::string declared(TSNode declarator) const {
        return cpp_declared(field_of(parse::parent_of(declarator), Field::type), declarator,
                            source_, tags_)
            .type;
    }

    /// What the function returns; a lambda's result is not told.
    std::string returned() const {
        if (ts_node_is_null(function_) || type_of(function_) == "lambda_expression") {
            return {};
        }
        return cpp_declared(field_of(function_, Field::type),
                            field_of(function_, Field::declarator), source_, tags_)
            .type;
    }

    std::string_view source_;
    Tags tags_;
    TSNode function_;
};

/// `T` of `class T = int`, `template <class> class T`, and of `int T`.
void add_parameter(TSNode parameter, std::string_view source, std::vector<std::string_view>& out) {
    if (type_of(parameter).find("type_parameter") == std::string_view::npos) {
        declared_variables(field_of(parameter, Field::declarator),
                           [&](TSNode name) { out.push_back(parse::node_text(name, source)); });
        for (const TSNode child : parse::named_children(parameter)) {
            if (type_of(child).find("type_parameter") != std::string_view::npos) {
                add_parameter(child, source, out);
            }
        }
        return;
    }
    for (const TSNode child : parse::named_children(parameter)) {
        if (type_of(child) == "type_identifier") {
            out.push_back(parse::node_text(child, source));
            return;
        }
    }
}

/// A name `is` holds for stands in `node`.
template <class Is>
bool mentions(TSNode node, std::string_view source, const Is& is) {
    std::vector<TSNode> pending{node};
    while (!pending.empty()) {
        const auto at = pending.back();
        pending.pop_back();
        if (const auto kind = type_of(at); kind == "type_identifier" || kind == "identifier") {
            if (is(parse::node_text(at, source))) {
                return true;
            }
            continue;
        }
        for (const TSNode child : parse::named_children(at)) {
            pending.push_back(child);
        }
    }
    return false;
}

/// An expression of cpp_types.hpp as Tier 3 writes a path of members, in C, where
/// a pointer and an array read as what they hold: `ops*{} [] .run` is `ops run`.
std::string c_path(std::string_view expression) {
    std::string out;
    while (!expression.empty()) {
        const auto cut = std::min(expression.find(' '), expression.size());
        auto step = expression.substr(0, cut);
        expression.remove_prefix(std::min(cut + 1, expression.size()));
        if (out.empty()) {
            if (!step.ends_with("{}")) {
                return {}; // a variable: the type engine has it, or nobody
            }
            step.remove_suffix(2);
            out = step.substr(0, step.find('*'));
            if (out.empty()) {
                return {};
            }
        } else if (step.starts_with('.') && !step.ends_with("()")) {
            out += ' ';
            out += step.substr(1);
        } else if (step != "[]" && step != "*") {
            return {};
        }
    }
    return out;
}

/// Lines and columns of ascending offsets, in one pass over the text.
class Places {
public:
    explicit Places(std::string_view source) : source_(source) {}

    Range operator()(Span at) {
        while (true) {
            const auto newline = source_.find('\n', next_);
            if (newline == std::string_view::npos || newline >= at.begin) {
                break;
            }
            next_ = static_cast<std::uint32_t>(newline) + 1;
            begins_ = next_;
            ++line_;
        }
        return {.bytes = at,
                .start_line = line_,
                .start_col = at.begin - begins_,
                .end_line = line_,
                .end_col = at.end - begins_};
    }

private:
    std::string_view source_;
    std::uint32_t next_ = 0;
    std::uint32_t begins_ = 0;
    std::uint32_t line_ = 0;
};

} // namespace

void CppUses::condition(TSNode directive) {
    for (const auto node :
         {field_of(directive, Field::name), field_of(directive, Field::condition)}) {
        if (!ts_node_is_null(node)) {
            asked_.push_back({ts_node_start_byte(node), ts_node_end_byte(node), RefContext::macro});
        }
    }
}

void CppUses::introduced(TSNode using_declaration) {
    // `using namespace a;` names every place that opens `a`, which is no use of any.
    bool space = false;
    for (const TSNode child : parse::children(using_declaration)) {
        space = space || type_of(child) == "namespace";
    }
    asked_.push_back({ts_node_start_byte(using_declaration), ts_node_end_byte(using_declaration),
                      space ? RefContext::import : RefContext::type});
}

void CppUses::undefine(TSNode argument) {
    const auto begin = ts_node_start_byte(argument);
    const auto name = ident_starting_at(source_, begin);
    if (!name.empty()) {
        const Span at{begin, begin + static_cast<std::uint32_t>(name.size())};
        defines_.push_back({kNone, {{.at = at, .context = RefContext::macro}}});
    }
}

MacroBody CppUses::define(TSNode node) {
    const auto [name, parameters] = macro_head(node);
    std::vector<std::string_view> names;
    bool variadic = false;
    bool named = false; // `args...` of GNU C
    for (const TSNode parameter : parse::children(parameters)) {
        const auto kind = type_of(parameter);
        if (kind == "identifier") {
            names.push_back(parse::node_text(parameter, source_));
        } else if (kind == "...") {
            variadic = true;
            if (!named) {
                names.emplace_back("__VA_ARGS__");
            }
        }
        named = kind == "identifier";
    }
    const auto begin = ts_node_end_byte(ts_node_is_null(parameters) ? name : parameters);
    auto body = macro_body(source_, {begin, directive_end(source_, begin)}, names, variadic);
    for (auto& use : body.uses) {
        if (!c_ && use.context == RefContext::type && !use.receiver.empty()) {
            use.receiver.clear(); // `struct node` is `node` in C++
            use.path = false;
        }
        if (!use.given_to.empty()) {
            given_.add(use.at.begin, use.given_to, use.index);
        }
    }
    if (!body.uses.empty()) {
        defines_.push_back({ts_node_start_byte(name), std::move(body.uses)});
    }
    return body;
}

void CppUses::prefixes(std::span<const parse::MacroSpan> macros) {
    for (const auto at : macros) {
        if (at.kind == parse::MacroSpan::Kind::call || at.kind == parse::MacroSpan::Kind::given) {
            defines_.push_back({kNone, cpp_called(source_, at)});
        }
        if (at.kind != parse::MacroSpan::Kind::word) {
            continue;
        }
        // `type`: a macro if one is called that, else the type it was taken from.
        defines_.push_back({kNone, {{.at = {at.begin, at.end}, .context = RefContext::type}}});
    }
}

void CppUses::designator(TSNode node) {
    const auto pair = parse::parent_of(node);
    if (ts_node_is_null(pair) || pair.id == designated_) {
        return; // read with the first of its designators
    }
    designated_ = pair.id;
    leave_functions(ts_node_start_byte(node));
    const auto function = functions_.empty() ? TSNode{} : functions_.back().node;
    (void)designated(pair, Initialized(source_, tags(), function).of(parse::parent_of(pair)),
                     source_, [&](TSNode name, const std::string& on) {
                         members_.push_back({.at = ts_node_start_byte(name), .on = on});
                         return true;
                     });
}

void CppUses::function(TSNode node) {
    if (type_of(node) == "catch_clause") {
        return; // what it returns, the function around it does
    }
    leave_functions(ts_node_start_byte(node));
    functions_.push_back({.end = ts_node_end_byte(node), .node = node});
}

void CppUses::leave_functions(std::uint32_t at) {
    while (!functions_.empty() && functions_.back().end <= at) {
        functions_.pop_back();
    }
}

void CppUses::initializer(TSNode node) {
    const auto first = ts_node_named_child(node, 0); // of `Pile<int>(1)` the name in it
    const auto name = type_of(first) == "template_method" ? field_of(first, Field::name) : first;
    if (type_of(name) == "field_identifier") {
        members_.push_back({.at = ts_node_start_byte(name), .on = "this *", .receiver = "this"});
    }
}

void CppUses::tagged(TSNode specifier) {
    const auto name = field_of(specifier, Field::name);
    if (c_ && !ts_node_is_null(name) && ts_node_is_null(field_of(specifier, Field::body))) {
        const auto kind = type_of(specifier); // struct_specifier, union_..., enum_...
        members_.push_back({.at = ts_node_start_byte(name),
                            .on = {},
                            .receiver = kind.substr(0, kind.find('_')),
                            .path = true});
    }
}

void CppUses::templated(TSNode node) {
    leave_templates(ts_node_start_byte(node));
    Template added{.end = ts_node_end_byte(node), .parameters = {}};
    for (const TSNode one : parse::named_children(field_of(node, Field::parameters))) {
        add_parameter(one, source_, added.parameters);
    }
    for (const auto name : added.parameters) {
        ++parameters_[name];
    }
    templates_.push_back(std::move(added));
}

void CppUses::leave_templates(std::uint32_t at) {
    for (; !templates_.empty() && templates_.back().end <= at; templates_.pop_back()) {
        for (const auto name : templates_.back().parameters) {
            --parameters_[name];
        }
    }
}

void CppUses::dependent_bases(TSNode specifier) {
    leave_templates(ts_node_start_byte(specifier));
    if (templates_.empty()) {
        return;
    }
    TSNode bases{};
    for (const TSNode child : parse::named_children(specifier)) {
        bases = type_of(child) == "base_class_clause" ? child : bases;
    }
    if (ts_node_is_null(bases)) {
        return;
    }
    const auto parameter = [&](std::string_view name) {
        const auto known = parameters_.find(name);
        return known != parameters_.end() && known->second != 0;
    };
    for (const TSNode base : parse::named_children(bases)) {
        if (mentions(base, source_, parameter)) {
            dependent_.push_back({ts_node_start_byte(base), ts_node_end_byte(base)});
        }
    }
}

void CppUses::offset_of(TSNode node) {
    const auto member = field_of(node, Field::member);
    const auto type = field_of(node, Field::type);
    if (!ts_node_is_null(member) && !ts_node_is_null(type)) {
        auto on = cpp_type_text(parse::node_text(type, source_), tags());
        members_.push_back(
            {.at = ts_node_start_byte(member), .on = on.empty() ? on : std::move(on) + "{}"});
    }
}

void CppUses::insert(FileFacts& facts, Interner& intern) {
    if (defines_.empty()) {
        return;
    }
    std::vector<std::pair<std::uint32_t, std::uint32_t>> macros; // name start -> row
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.defs.kind[d] == DefKind::macro) {
            macros.emplace_back(facts.defs.name_range[d].bytes.begin, d);
        }
    }
    std::ranges::sort(macros);
    std::ranges::sort(defines_, {}, [](const Define& d) { return d.uses.front().at.begin; });
    auto& refs = facts.refs;
    Places place(source_);
    // The grammar ends a body at a comment and reads on: those names have rows.
    const auto read = refs.size();
    const auto has_row = [&](std::uint32_t at) {
        const auto begin = [](const Range& r) { return r.bytes.begin; };
        return std::ranges::binary_search(std::span(refs.range).first(read), at, {}, begin);
    };
    for (const auto& define : defines_) {
        const auto row = std::ranges::lower_bound(macros, std::pair{define.name, std::uint32_t{0}});
        const bool known = row != macros.end() && row->first == define.name;
        for (const auto& use : define.uses) {
            if (has_row(use.at.begin)) {
                continue;
            }
            const auto name = source_.substr(use.at.begin, use.at.end - use.at.begin);
            refs.context.push_back(use.context);
            refs.name.push_back(intern(name));
            refs.range.push_back(place(use.at));
            refs.enclosing.push_back(known ? row->second : definition_at(facts, use.at.begin));
            refs.receiver.push_back(intern(use.receiver));
            refs.receiver_is_path.push_back(use.path ? 1 : 0);
            refs.receiver_type.emplace_back();
            refs.receiver_via.push_back(TypeVia::none);
            refs.guarded.push_back(0);
            refs.mixin.push_back(0);
        }
    }
    std::vector<std::uint32_t> order(refs.size());
    std::iota(order.begin(), order.end(), std::uint32_t{0});
    std::ranges::stable_sort(order, {}, [&](std::uint32_t r) { return refs.range[r].bytes.begin; });
    each_refs_column(refs, [&](auto& column) {
        std::remove_reference_t<decltype(column)> sorted;
        sorted.reserve(order.size());
        for (const auto r : order) {
            sorted.push_back(column[r]);
        }
        column = std::move(sorted);
    });
}

void CppUses::finish(FileFacts& facts, Interner& intern, std::string_view guard) {
    std::ranges::sort(asked_, {}, &Asked::begin);
    std::ranges::sort(members_, {}, &Member::at);
    std::ranges::sort(dependent_, {}, &Span::begin);
    auto& refs = facts.refs;
    for (std::uint32_t r = 0; !dependent_.empty() && r < refs.size(); ++r) {
        const auto at = refs.range[r].bytes.begin;
        const auto base = std::ranges::upper_bound(dependent_, at, {}, &Span::begin);
        if (refs.context[r] == RefContext::inherit && base != dependent_.begin() &&
            at < std::prev(base)->end) {
            refs.guarded[r] = 1;
        }
    }
    std::vector<std::uint8_t> drop(refs.size());
    auto asked = asked_.begin();
    auto member = members_.begin();
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        const auto at = refs.range[r].bytes.begin;
        const bool bare = refs.receiver[r].length == 0;
        if (bare && !guard.empty() && facts.str(refs.name[r]) == guard) {
            drop[r] = 1;
            continue;
        }
        for (; asked != asked_.end() && asked->end <= at; ++asked) {
        }
        if (asked != asked_.end() && asked->begin <= at) {
            refs.context[r] = asked->as;
            drop[r] = asked->as == RefContext::import ? 1 : 0;
            continue;
        }
        for (; member != members_.end() && member->at < at; ++member) {
        }
        if (member == members_.end() || member->at != at) {
            continue;
        }
        refs.receiver[r] = intern(member->receiver);
        refs.receiver_is_path[r] = member->path ? 1 : 0;
        if (const auto on = c_ ? c_path(member->on) : std::string{}; !on.empty()) {
            refs.receiver_type[r] = intern(on);
            refs.receiver_via[r] =
                on.find(' ') == std::string::npos ? TypeVia::type : TypeVia::member_path;
        }
    }
    keep_refs(refs, [&](std::size_t r) { return drop[r] == 0; });
}

} // namespace ulsp::analysis::extract::detail
