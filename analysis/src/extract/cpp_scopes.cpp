#include "cpp_scopes.hpp"

#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "collector_nodes.hpp"
#include "cpp_acts.hpp"
#include "cpp_arity.hpp"
#include "cpp_declarators.hpp"
#include "cpp_locals.hpp"
#include "cpp_receivers.hpp"
#include "cpp_regions.hpp"
#include "def_attributes.hpp"
#include "interner.hpp"

#include <algorithm>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

class Walk {
public:
    Walk(FileFacts& facts, TSNode root, std::string_view source, std::pmr::memory_resource* scratch)
        : f_(facts), cpp_(facts.cpp.edit()), root_(root), source_(source),
          intern_(facts.strings, scratch), statics_(scratch), receivers_(source) {
        scopes_.push_back({span_of(root), CppScope::file, 0, false});
    }

    bool run(const std::stop_token& stop);
    void finish();

private:
    struct Open {
        Span span;
        CppScope kind;
        std::uint32_t depth;
        bool awaits_parameters;
        bool awaits_template_parameters = false;
    };

    void enter(TSNode node, Act act, std::uint32_t depth);
    /// `at`: where the declared names become visible; kNone: after each.
    void declare(TSNode node, std::uint32_t at = kNone);
    /// `value`: what cpp_types.hpp says of it, read at `value_at`.
    void hide(TSNode name, std::uint32_t at, std::string_view type, std::string value = {},
              std::uint32_t value_at = 0);
    /// `T* operator&()`, `T* operator&(S&)`: kept as a hidden name `&`.
    void address_operator(TSNode declarator);
    void open_namespace(TSNode node, std::uint32_t depth);
    void using_statement(TSNode node);
    void call_arguments(TSNode node);
    CppLocals::Argument argument(TSNode node) const;
    void match_inline_namespaces();

    std::string_view text(TSNode node) const { return parse::node_text(node, source_); }

    void push(Span span, CppScope kind, std::uint32_t depth, bool awaits_parameters = false) {
        scopes_.push_back({span, kind, depth, awaits_parameters});
    }

    FileFacts& f_;
    CppFacts& cpp_;
    TSNode root_;
    std::string_view source_;
    Interner intern_;
    std::pmr::vector<Span> statics_;
    std::vector<Open> scopes_;
    CppLocals locals_;
    /// The first bytes of the inline namespaces' names.
    std::vector<std::uint32_t> inlined_;
    CppArities arities_;
    CppRegions regions_;
    CppReceivers receivers_;
};

bool Walk::run(const std::stop_token& stop) {
    static const std::vector<Act> acts = acts_of(ts_node_language(root_));
    parse::TreeCursor cursor(root_);
    std::uint32_t depth = 0;
    bool more = true;
    bool complete = true;
    for (std::uint32_t seen = 0; more; ++seen) {
        constexpr std::uint32_t poll_mask = 1023;
        if ((seen & poll_mask) == 0 && stop.stop_requested()) {
            complete = false;
            break;
        }
        const auto node = cursor.node();
        const auto symbol = ts_node_symbol(node);
        if (const auto act = symbol < acts.size() ? acts[symbol] : Act::none; act != Act::none) {
            enter(node, act, depth);
        }
        if (ts_tree_cursor_goto_first_child(cursor.get())) {
            ++depth;
            continue;
        }
        for (;;) {
            while (scopes_.size() > 1 && scopes_.back().depth >= depth) {
                scopes_.pop_back();
            }
            if (ts_tree_cursor_goto_next_sibling(cursor.get())) {
                break;
            }
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                more = false;
                break;
            }
            --depth;
        }
    }
    return complete;
}

void Walk::enter(TSNode node, Act act, std::uint32_t depth) {
    switch (act) {
    case Act::none:
        break;
    case Act::space:
        open_namespace(node, depth);
        break;
    case Act::type:
        if (const auto body = field_of(node, Field::body); !ts_node_is_null(body)) {
            push(span_of(body), CppScope::type, depth);
        }
        break;
    case Act::block:
        push(span_of(node), CppScope::block, depth);
        break;
    case Act::range_for:
        push(span_of(node), CppScope::block, depth);
        // Not yet declared in what the loop ranges over.
        if (const auto body = field_of(node, Field::body); !ts_node_is_null(body)) {
            declare(node, ts_node_start_byte(body));
        }
        break;
    case Act::function:
    case Act::declaration:
        if (scopes_.back().kind < CppScope::type) {
            for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
                const auto child = ts_node_named_child(node, i);
                if (type_of(child) == "storage_class_specifier" && text(child) == "static") {
                    statics_.push_back(span_of(node));
                }
            }
        }
        if (scopes_.back().kind != CppScope::block || act == Act::function) {
            receivers_.declaration(node);
        }
        if (act == Act::declaration) {
            declare(node);
            break;
        }
        arities_.definition(node);
        [[fallthrough]];
    case Act::callable:
        push(span_of(node), CppScope::block, depth, true);
        scopes_.back().awaits_template_parameters = type_of(node) == "lambda_expression";
        break;
    case Act::declarator:
        arities_.function(node, source_);
        address_operator(node);
        break;
    case Act::capture: { // visible from the end of the list, not in the next initializer
        const auto value = field_of(node, Field::right);
        const auto list = ts_node_parent(node);
        hide(field_of(node, Field::left),
             ts_node_end_byte(type_of(list) == "lambda_capture_specifier" ? list : node), "?",
             cpp_expression(value, source_), ts_node_start_byte(value));
        break;
    }
    case Act::parameters:
        if (scopes_.back().awaits_parameters) {
            scopes_.back().awaits_parameters = false;
        } else {
            push(span_of(node), CppScope::block, depth); // a prototype's, or a nested declarator's
        }
        break;
    case Act::template_:
        arities_.templated(node, source_);
        push(span_of(node), CppScope::block, depth);
        scopes_.back().awaits_template_parameters = true;
        break;
    case Act::template_parameters:
        if (scopes_.back().awaits_template_parameters) {
            scopes_.back().awaits_template_parameters = false;
        } else {
            push(span_of(node), CppScope::block, depth); // `template <class> class T`
        }
        break;
    case Act::type_parameter:
        for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
            if (const auto child = ts_node_named_child(node, i);
                type_of(child) == "type_identifier") {
                hide(child, ts_node_end_byte(node), "?", "="); // not yet visible in its own default
                break;
            }
        }
        break;
    case Act::type_alias:
        hide(field_of(node, Field::name), ts_node_end_byte(node), "?",
             scopes_.back().kind == CppScope::block
                 ? "="
                 : "=" + cpp_type_text(text(field_of(node, Field::type))));
        break;
    case Act::space_alias:
        if (const auto [name, target] = alias_parts(node);
            !ts_node_is_null(name) && !ts_node_is_null(target)) {
            auto& aliases = f_.namespace_aliases;
            aliases.name.push_back(intern_(text(name)));
            aliases.target.push_back(intern_(text(target)));
            aliases.statement.push_back(span_of(node));
            aliases.scope.push_back(scopes_.back().span);
            aliases.scope_kind.push_back(scopes_.back().kind);
        }
        break;
    case Act::using_:
        using_statement(node);
        break;
    case Act::enum_: {
        const auto name = field_of(node, Field::name);
        if (!ts_node_is_null(name) && !ts_node_is_null(field_of(node, Field::body)) &&
            !scoped_enum(node)) {
            auto& usings = cpp_.usings;
            usings.path.push_back(intern_(text(name)));
            usings.statement.push_back(span_of(node));
            usings.scope.push_back(scopes_.back().span);
            usings.scope_kind.push_back(scopes_.back().kind);
            usings.enumerators.push_back(1);
        }
        break;
    }
    case Act::call:
        arities_.call(node);
        call_arguments(node);
        receivers_.call(node);
        break;
    case Act::include:
        if (const auto path = type_of(field_of(node, Field::path));
            path != "string_literal" && path != "system_lib_string") {
            f_.cpp_preproc_sensitive = true;
        }
        break;
    case Act::macro:
        if (const auto name = field_of(node, Field::name); text(name) != regions_.guard()) {
            cpp_.macro.push_back(intern_(text(name)));
            cpp_.macro_at.push_back(ts_node_end_byte(node));
        }
        regions_.define(text(field_of(node, Field::name))); // a second `#ifndef` of it is no guard
        break;
    case Act::directive: {
        const auto directive = text(field_of(node, Field::directive));
        if (directive.ends_with("include_next")) {
            f_.cpp_preproc_sensitive = true;
        } else if (const auto argument = field_of(node, Field::argument);
                   directive.ends_with("pragma") && !ts_node_is_null(argument) &&
                   text(argument).starts_with("once")) {
            cpp_.include_once = cpp_.include_once || !regions_.in_branch();
        }
        break;
    }
    case Act::stray: // a directive where the tree expects none
        if (const auto name = text(node); name.ends_with("endif")) {
            regions_.close(ts_node_start_byte(node));
        } else if (name.ends_with("else") || name.find("elif") != std::string_view::npos) {
            regions_.next(ts_node_start_byte(node), source_);
        } else if (name.find("if") != std::string_view::npos) {
            regions_.open(ts_node_start_byte(node), source_,
                          scopes_.back().kind == CppScope::block);
        }
        break;
    case Act::if_:
        regions_.open(ts_node_start_byte(node), source_, scopes_.back().kind == CppScope::block);
        break;
    case Act::else_:
        regions_.next(ts_node_start_byte(node), source_);
        break;
    case Act::endif:
        if (!ts_node_is_missing(node)) { // error recovery invents one
            regions_.close(ts_node_start_byte(node));
        }
        break;
    }
}

void Walk::open_namespace(TSNode node, std::uint32_t depth) {
    const auto name = field_of(node, Field::name);
    const auto mark_inline = [&](TSNode parent, auto&& self) -> void {
        for (std::uint32_t i = 0; i + 1 < ts_node_child_count(parent); ++i) {
            const auto child = ts_node_child(parent, i);
            if (type_of(child) == "nested_namespace_specifier") {
                self(child, self);
            }
            if (type_of(child) != "inline") {
                continue;
            }
            // `inline namespace v1`, or `::inline v1` inside a path.
            const auto named = ts_node_eq(parent, node) ? name : ts_node_child(parent, i + 1);
            if (!ts_node_is_null(named)) {
                inlined_.push_back(ts_node_start_byte(named));
            }
        }
        if (const auto last = ts_node_child(parent, ts_node_child_count(parent) - 1);
            !ts_node_eq(parent, node) && type_of(last) == "nested_namespace_specifier") {
            self(last, self);
        }
    };
    mark_inline(node, mark_inline);
    push(span_of(field_of(node, Field::body)),
         ts_node_is_null(name) ? CppScope::anonymous : CppScope::space, depth);
}

void Walk::using_statement(TSNode node) {
    const auto [form, name] = using_parts(node);
    if (ts_node_is_null(name)) {
        return;
    }
    const auto path = intern_(text(name));
    const auto& scope = scopes_.back();
    if (form == "namespace") {
        auto& directives = f_.namespace_directives;
        directives.name.push_back(path);
        directives.statement.push_back(span_of(node));
        directives.scope.push_back(scope.span);
        directives.scope_kind.push_back(scope.kind);
        return;
    }
    auto& usings = cpp_.usings;
    usings.path.push_back(path);
    usings.statement.push_back(span_of(node));
    usings.scope.push_back(scope.span);
    usings.scope_kind.push_back(scope.kind);
    usings.enumerators.push_back(form == "enum" ? 1 : 0);
}

void Walk::declare(TSNode node, std::uint32_t at) {
    const auto type_node = field_of(node, Field::type);
    const auto type = ts_node_is_null(type_node) ? "?" : spelled_type(type_node, source_);
    for (std::uint32_t i = 0; i < ts_node_child_count(node); ++i) {
        const char* const field = ts_node_field_name_for_child(node, i);
        if (field != nullptr && std::string_view(field) == "declarator") {
            const auto declarator = ts_node_child(node, i);
            auto one = scopes_.back().kind >= CppScope::type
                           ? cpp_declared(type_node, declarator, source_)
                           : CppDeclared{};
            if (const auto over = field_of(node, Field::right); // `for (auto& s : all)`
                one.type.empty() && !ts_node_is_null(over) && text(type_node) == "auto") {
                one.type = cpp_expression(over, source_);
                one.at = ts_node_start_byte(over);
                one.type += one.type.empty() ? "" : " each";
            }
            bool variable = false;
            declared_variables(declarator, [&](TSNode name) {
                const bool whole = ts_node_eq(name, one.name) && !one.function;
                hide(name, at == kNone ? ts_node_end_byte(name) : at, type,
                     whole ? one.type : std::string{}, one.at);
                variable = true;
            });
            if (!variable && one.function && scopes_.back().kind == CppScope::block) {
                const auto after = ts_node_end_byte(one.name); // or `S s(x);`
                locals_.add(CppLocals::Name{.text = text(one.name),
                                            .at = after,
                                            .scope = scopes_.back().span,
                                            .kind = CppScope::block,
                                            .type = "?",
                                            .used = false,
                                            .value = std::move(one.type),
                                            .value_at = after,
                                            .function = true});
            }
        }
    }
}

void Walk::hide(TSNode name, std::uint32_t at, std::string_view type, std::string value,
                std::uint32_t value_at) {
    if (ts_node_is_null(name) || ts_node_end_byte(name) == ts_node_start_byte(name)) {
        return; // error recovery's zero-width MISSING name
    }
    const auto& scope = scopes_.back();
    locals_.add(CppLocals::Name{.text = text(name),
                                .at = at,
                                .scope = scope.span,
                                .kind = scope.kind,
                                .type = type,
                                .used = false,
                                .value = std::move(value),
                                .value_at = value_at});
}

void Walk::address_operator(TSNode declarator) {
    const auto name = field_of(declarator, Field::declarator);
    const auto spelled = text(name);
    if (type_of(name) != "operator_name" || !spelled.ends_with('&') || spelled.ends_with("&&")) {
        return;
    }
    const auto* scope = &scopes_.back();
    while (scope->kind == CppScope::block && scope != scopes_.data()) {
        --scope; // the function's own, its template's
    }
    bool member = scope->kind == CppScope::type;
    for (auto up = ts_node_parent(declarator);
         member && !ts_node_is_null(up) && ts_node_start_byte(up) > scope->span.begin;
         up = ts_node_parent(up)) {
        member = type_of(up) != "friend_declaration";
    }
    // Only a proven `a & b` is passed over: `(void)` or a pack may be the unary one.
    if (cpp_plain_parameters(field_of(declarator, Field::parameters), source_) ==
        (member ? 1U : 2U)) {
        return;
    }
    const auto at = ts_node_end_byte(name);
    locals_.add(CppLocals::Name{.text = spelled.substr(spelled.size() - 1),
                                .at = at,
                                .scope = member ? scope->span : scopes_.front().span,
                                .kind = member ? CppScope::type : CppScope::file,
                                .type = "?",
                                .used = false});
}

CppLocals::Argument Walk::argument(TSNode node) const {
    for (auto at = node;; at = ts_node_named_child(at, 0)) {
        const auto kind = type_of(at);
        if (kind == "identifier") {
            return {0, "?", text(at), ts_node_start_byte(at)};
        }
        if (kind == "compound_literal_expression") {
            return {0, spelled_type(field_of(at, Field::type), source_)};
        }
        if (kind == "call_expression") {
            // `ns::X()`: a construction if `ns::X` proves to be a type.
            const auto callee = field_of(at, Field::function);
            return {0, type_of(callee) == "qualified_identifier" ? spelled_type(callee, source_)
                                                                 : "?"};
        }
        if (kind.ends_with("_literal") || kind == "true" || kind == "false" || kind == "null" ||
            kind == "concatenated_string" || kind == "comment") {
            return {0, {}};
        }
        if (kind != "pointer_expression" && kind != "parenthesized_expression") {
            return {0, "?"};
        }
    }
}

void Walk::call_arguments(TSNode node) {
    auto callee = field_of(node, Field::function);
    if (type_of(callee) == "template_function") { // `get<0>(x)`
        callee = field_of(callee, Field::name);
    }
    if (type_of(callee) != "identifier") {
        return; // only an unqualified call looks its arguments' namespaces up
    }
    const auto list = field_of(node, Field::arguments);
    for (std::uint32_t i = 0; i < ts_node_named_child_count(list); ++i) {
        auto found = argument(ts_node_named_child(list, i));
        found.call = ts_node_start_byte(callee);
        locals_.add(found);
    }
}

void Walk::match_inline_namespaces() {
    std::ranges::sort(inlined_);
    for (std::uint32_t d = 0; d < f_.defs.size(); ++d) {
        if (f_.defs.kind[d] == DefKind::module &&
            std::ranges::binary_search(inlined_, f_.defs.name_range[d].bytes.begin)) {
            cpp_.inline_namespaces.push_back(d);
        }
    }
}

void Walk::finish() {
    mark_scopes(statics_, Visibility::file, f_.defs);
    regions_.finish(cpp_, static_cast<std::uint32_t>(source_.size()));
    receivers_.read(locals_);
    locals_.finish(f_, intern_, source_);
    receivers_.finish(f_, intern_, locals_);
    arities_.finish(f_);
    match_inline_namespaces();
    cpp_.include_once = cpp_.include_once || regions_.read_once(source_);
    f_.cpp_preproc_sensitive = f_.cpp_preproc_sensitive || disguised_directive(source_);
}

} // namespace

bool cpp_scopes_into(FileFacts& facts, TSNode root, std::string_view source,
                     const std::stop_token& stop, std::pmr::memory_resource* scratch) {
    Walk walk(facts, root, source, scratch);
    if (!walk.run(stop)) {
        return false;
    }
    walk.finish();
    return true;
}

} // namespace ulsp::analysis::extract::detail
