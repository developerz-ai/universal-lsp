#include "cpp_scopes.hpp"

#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "collector_nodes.hpp"
#include "cpp_acts.hpp"
#include "cpp_arity.hpp"
#include "cpp_declarators.hpp"
#include "cpp_locals.hpp"
#include "cpp_regions.hpp"
#include "cpp_template_names.hpp"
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
          intern_(facts.strings, scratch), statics_(scratch) {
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
    void hide(TSNode name, std::uint32_t at, std::string_view type);
    void open_namespace(TSNode node, std::uint32_t depth);
    void using_statement(TSNode node);
    void call_arguments(TSNode node);
    CppLocals::Argument argument(TSNode node) const;
    void match_inline_namespaces();
    void class_template(TSNode node);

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
    std::vector<std::uint32_t> inlined_; // First bytes of the inline namespaces' names.

    struct ClassTemplate {
        std::uint32_t at;
        std::string kinds;
        std::vector<std::pair<std::uint32_t, std::string_view>> defaults;
        std::vector<std::pair<std::uint32_t, std::string_view>> names;
    };

    std::vector<ClassTemplate> templates_;
    CppArities arities_;
    CppRegions regions_;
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
        if (const auto body = field_of(node, "body"); !ts_node_is_null(body)) {
            push(span_of(body), CppScope::type, depth);
        }
        break;
    case Act::block:
        push(span_of(node), CppScope::block, depth);
        break;
    case Act::range_for:
        push(span_of(node), CppScope::block, depth);
        // Not yet declared in what the loop ranges over.
        if (const auto body = field_of(node, "body"); !ts_node_is_null(body)) {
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
        break;
    case Act::parameters:
        if (scopes_.back().awaits_parameters) {
            scopes_.back().awaits_parameters = false;
        } else {
            push(span_of(node), CppScope::block, depth); // a prototype's, or a nested declarator's
        }
        break;
    case Act::template_:
        arities_.templated(node, source_);
        class_template(node);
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
                hide(child, ts_node_end_byte(node), "?"); // not yet visible in its own default
                break;
            }
        }
        break;
    case Act::type_alias:
        hide(field_of(node, "name"), ts_node_end_byte(node), "?");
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
        const auto name = field_of(node, "name");
        if (!ts_node_is_null(name) && !ts_node_is_null(field_of(node, "body")) &&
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
        break;
    case Act::include:
        if (const auto path = type_of(field_of(node, "path"));
            path != "string_literal" && path != "system_lib_string") {
            f_.cpp_preproc_sensitive = true;
        }
        break;
    case Act::macro:
        if (const auto name = field_of(node, "name"); text(name) != regions_.guard()) {
            cpp_.macro.push_back(intern_(text(name)));
            cpp_.macro_at.push_back(ts_node_end_byte(node));
        }
        regions_.define(text(field_of(node, "name"))); // a second `#ifndef` of it is no guard
        break;
    case Act::directive: {
        const auto directive = text(field_of(node, "directive"));
        if (directive.ends_with("include_next")) {
            f_.cpp_preproc_sensitive = true;
        } else if (const auto argument = field_of(node, "argument");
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
    const auto name = field_of(node, "name");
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
    push(span_of(field_of(node, "body")),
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
    const auto type_node = field_of(node, "type");
    const auto type = ts_node_is_null(type_node) ? "?" : spelled_type(type_node, source_);
    for (std::uint32_t i = 0; i < ts_node_child_count(node); ++i) {
        const char* const field = ts_node_field_name_for_child(node, i);
        if (field != nullptr && std::string_view(field) == "declarator") {
            declared_variables(ts_node_child(node, i), [&](TSNode name) {
                hide(name, at == kNone ? ts_node_end_byte(name) : at, type);
            });
        }
    }
}

void Walk::hide(TSNode name, std::uint32_t at, std::string_view type) {
    if (ts_node_is_null(name) || ts_node_end_byte(name) == ts_node_start_byte(name)) {
        return; // error recovery's zero-width MISSING name
    }
    const auto& scope = scopes_.back();
    locals_.add(CppLocals::Name{text(name), at, scope.span, scope.kind, type, false});
}

CppLocals::Argument Walk::argument(TSNode node) const {
    for (auto at = node;; at = ts_node_named_child(at, 0)) {
        const auto kind = type_of(at);
        if (kind == "identifier") {
            return {0, "?", text(at), ts_node_start_byte(at)};
        }
        if (kind == "compound_literal_expression") {
            return {0, spelled_type(field_of(at, "type"), source_)};
        }
        if (kind == "call_expression") {
            // `ns::X()`: a construction if `ns::X` proves to be a type.
            const auto callee = field_of(at, "function");
            return {0, type_of(callee) == "qualified_identifier" ? spelled_type(callee, source_)
                                                                 : "?"};
        }
        if (kind == "number_literal") {
            const auto value = text(at);
            if (!value.empty() && value.find_first_not_of("0123456789") == value.npos &&
                (value.size() < 5 || (value.size() == 5 && value <= "32767"))) {
                return {0, "@int"};
            }
            return {0, floating_literal_type(value)};
        }
        if (kind.ends_with("_literal") || kind == "true" || kind == "false" || kind == "null" ||
            kind == "concatenated_string") {
            return {0, "?"};
        }
        if (kind != "pointer_expression" && kind != "parenthesized_expression") {
            return {0, "?"};
        }
    }
}

void Walk::call_arguments(TSNode node) {
    auto callee = field_of(node, "function");
    // `f<0>(x)`: the explicit template arguments wrap the callee name.
    if (const auto kind = type_of(callee);
        kind == "template_function" || kind == "template_method") {
        callee = field_of(callee, "name");
    }
    if (type_of(callee) != "identifier") {
        return; // only an unqualified call looks its arguments' namespaces up
    }
    const auto list = field_of(node, "arguments");
    for (std::uint32_t i = 0; i < ts_node_named_child_count(list); ++i) {
        const auto child = ts_node_named_child(list, i);
        if (ts_node_is_extra(child))
            continue;
        auto found = argument(child);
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

void Walk::class_template(TSNode node) {
    const auto list = field_of(node, "parameters");
    if (ts_node_is_null(list) || ts_node_has_error(list)) {
        return;
    }
    std::string kinds;
    std::vector<std::pair<std::uint32_t, std::string_view>> defaults, names;
    for (std::uint32_t i = 0; i < ts_node_named_child_count(list); ++i) {
        const auto parameter = ts_node_named_child(list, i);
        if (ts_node_is_extra(parameter)) {
            continue;
        }
        const auto kind = type_of(parameter);
        if (auto name = template_parameter_name(parameter); !ts_node_is_null(name)) {
            names.emplace_back(static_cast<std::uint32_t>(kinds.size()), text(name));
        }
        if (auto value = template_parameter_default(parameter); !ts_node_is_null(value)) {
            defaults.emplace_back(static_cast<std::uint32_t>(kinds.size()), text(value));
        }
        char code = kind == "template_template_parameter_declaration" ? 'm'
                    : kind.ends_with("type_parameter_declaration")    ? 't'
                    : kind.ends_with("parameter_declaration")         ? 'v'
                                                                      : '?';
        bool pack = kind.starts_with("variadic_");
        for (std::uint32_t j = 0; j < ts_node_child_count(parameter); ++j) {
            const auto child = ts_node_child(parameter, j);
            if (type_of(child) == "=") {
                break;
            }
            if (type_of(child) == "..." || type_of(child) == "variadic_declarator" ||
                (code == 'm' && type_of(child) == "variadic_type_parameter_declaration")) {
                pack = true;
            }
        }
        if (pack && code != '?') {
            code = static_cast<char>(code - 'a' + 'A');
        }
        kinds += code;
    }
    for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
        const auto child = ts_node_named_child(node, i);
        const auto name = template_declared_name(child);
        if (!ts_node_is_null(name)) {
            templates_.push_back({ts_node_start_byte(name), kinds, defaults, names});
        }
    }
}

void Walk::finish() {
    mark_scopes(statics_, Visibility::file, f_.defs);
    regions_.finish(cpp_, static_cast<std::uint32_t>(source_.size()));
    locals_.finish(f_, intern_, source_);
    arities_.finish(f_);
    match_inline_namespaces();
    std::ranges::stable_sort(templates_, {}, &ClassTemplate::at);
    for (std::uint32_t d = 0; d < f_.defs.size(); ++d) {
        const auto at = f_.defs.name_range[d].bytes.begin;
        auto it = std::ranges::lower_bound(templates_, at, {}, &ClassTemplate::at);
        for (; it != templates_.end() && it->at == at; ++it) {
            const auto owner = static_cast<std::uint32_t>(cpp_.template_definition.size());
            cpp_.template_definition.push_back(d);
            cpp_.template_kinds.push_back(intern_(it->kinds));
            for (const auto& [parameter, name] : it->names) {
                cpp_.template_parameter_owner.push_back(owner);
                cpp_.template_parameter_index.push_back(parameter);
                cpp_.template_parameter_name.push_back(intern_(name));
            }
            for (const auto& [parameter, value] : it->defaults) {
                cpp_.template_default_owner.push_back(owner);
                cpp_.template_default_parameter.push_back(parameter);
                cpp_.template_default_type.push_back(intern_(value));
            }
        }
    }
    cpp_.include_once = cpp_.include_once || regions_.read_once(source_);
    f_.cpp_preproc_sensitive = f_.cpp_preproc_sensitive || disguised_directive(source_, root_);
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
