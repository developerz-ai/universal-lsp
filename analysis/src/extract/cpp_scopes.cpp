#include "cpp_scopes.hpp"

#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "collector_nodes.hpp"
#include "cpp_acts.hpp"
#include "cpp_arity.hpp"
#include "cpp_declarators.hpp"
#include "def_attributes.hpp"
#include "interner.hpp"

#include <algorithm>
#include <unordered_map>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

bool contains(Span outer, std::uint32_t at) {
    return outer.begin <= at && at < outer.end;
}

class Walk {
public:
    Walk(FileFacts& facts, TSNode root, std::string_view source, std::pmr::memory_resource* scratch)
        : f_(facts), root_(root), source_(source), intern_(facts.strings, scratch),
          guard_(include_guard(root, source)), statics_(scratch) {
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

    struct Name {
        std::string_view text;
        std::uint32_t at;
        Span scope;
        CppScope kind;
        std::string_view type;
        bool used;
    };

    struct Argument {
        std::uint32_t call; // the callee name's first byte
        std::string_view type;
    };

    void enter(TSNode node, Act act, std::uint32_t depth);
    void declare(TSNode node);
    void hide(TSNode name, std::uint32_t at, std::string_view type);
    void open_namespace(TSNode node, std::uint32_t depth);
    void using_statement(TSNode node);
    void call_arguments(TSNode node);
    std::string_view argument_type(TSNode node) const;
    /// The innermost block-scope name `text` means at `at`, or null.
    const Name* local(std::string_view text, std::uint32_t at) const;
    void bind_references();
    void drop_references(const std::vector<std::uint8_t>& drop);

    std::string_view text(TSNode node) const { return parse::node_text(node, source_); }

    void push(Span span, CppScope kind, std::uint32_t depth, bool awaits_parameters = false) {
        scopes_.push_back({span, kind, depth, awaits_parameters});
    }

    FileFacts& f_;
    TSNode root_;
    std::string_view source_;
    Interner intern_;
    TSNode guard_;
    std::pmr::vector<Span> statics_;
    std::vector<Open> scopes_;
    std::vector<Name> names_;
    std::unordered_map<std::string_view, std::vector<std::uint32_t>> by_name_;
    std::vector<Argument> arguments_;
    CppArities arities_;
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
        if (const auto count = ts_node_named_child_count(node); count >= 2) {
            auto& aliases = f_.namespace_aliases;
            aliases.name.push_back(intern_(text(ts_node_named_child(node, 0))));
            aliases.target.push_back(intern_(text(ts_node_named_child(node, count - 1))));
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
        const auto scoped = type_of(ts_node_child(node, 1));
        if (!ts_node_is_null(name) && !ts_node_is_null(field_of(node, "body")) &&
            scoped != "class" && scoped != "struct") {
            auto& usings = f_.cpp.usings;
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
        if (const auto name = field_of(node, "name");
            ts_node_is_null(guard_) || text(name) != text(field_of(guard_, "name"))) {
            f_.cpp.macro.push_back(intern_(text(name)));
            f_.cpp.macro_at.push_back(ts_node_end_byte(node));
        }
        break;
    case Act::directive: {
        const auto directive = text(field_of(node, "directive"));
        if (directive.ends_with("include_next")) {
            f_.cpp_preproc_sensitive = true;
        } else if (const auto argument = field_of(node, "argument");
                   directive.ends_with("pragma") && !ts_node_is_null(argument) &&
                   text(argument).starts_with("once")) {
            f_.cpp.include_once = true;
        }
        break;
    }
    case Act::conditional: {
        if (ts_node_is_null(guard_) || !ts_node_eq(node, guard_)) {
            f_.cpp.conditionals.push_back(cpp_branch(node));
        }
        break;
    }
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
            const auto at = ts_node_is_null(named) ? 0 : ts_node_start_byte(named);
            for (std::uint32_t d = 0; !ts_node_is_null(named) && d < f_.defs.size(); ++d) {
                if (f_.defs.kind[d] == DefKind::module && f_.defs.name_range[d].bytes.begin == at) {
                    f_.cpp.inline_namespaces.push_back(d);
                }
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
    const auto count = ts_node_named_child_count(node);
    if (count == 0) {
        return;
    }
    const auto path = intern_(text(ts_node_named_child(node, count - 1)));
    const auto form = type_of(ts_node_child(node, 1));
    const auto& scope = scopes_.back();
    if (form == "namespace") {
        auto& directives = f_.namespace_directives;
        directives.name.push_back(path);
        directives.statement.push_back(span_of(node));
        directives.scope.push_back(scope.span);
        directives.scope_kind.push_back(scope.kind);
        return;
    }
    auto& usings = f_.cpp.usings;
    usings.path.push_back(path);
    usings.statement.push_back(span_of(node));
    usings.scope.push_back(scope.span);
    usings.scope_kind.push_back(scope.kind);
    usings.enumerators.push_back(form == "enum" ? 1 : 0);
}

void Walk::declare(TSNode node) {
    const auto type_node = field_of(node, "type");
    const auto type = ts_node_is_null(type_node) ? "?" : spelled_type(type_node, source_);
    for (std::uint32_t i = 0; i < ts_node_child_count(node); ++i) {
        const char* const field = ts_node_field_name_for_child(node, i);
        if (field != nullptr && std::string_view(field) == "declarator") {
            declared_variables(ts_node_child(node, i),
                               [&](TSNode name) { hide(name, ts_node_end_byte(name), type); });
        }
    }
}

void Walk::hide(TSNode name, std::uint32_t at, std::string_view type) {
    if (ts_node_is_null(name) || ts_node_end_byte(name) == ts_node_start_byte(name)) {
        return; // error recovery's zero-width MISSING name
    }
    const auto& scope = scopes_.back();
    by_name_[text(name)].push_back(static_cast<std::uint32_t>(names_.size()));
    names_.push_back({text(name), at, scope.span, scope.kind, type, false});
}

const Walk::Name* Walk::local(std::string_view text, std::uint32_t at) const {
    const Name* best = nullptr;
    if (const auto it = by_name_.find(text); it != by_name_.end()) {
        for (const auto n : it->second) {
            const auto& name = names_[n];
            if (name.kind == CppScope::block && name.at <= at && contains(name.scope, at) &&
                (best == nullptr || name.scope.begin >= best->scope.begin)) {
                best = &name;
            }
        }
    }
    return best;
}

std::string_view Walk::argument_type(TSNode node) const {
    for (auto at = node;; at = ts_node_named_child(at, 0)) {
        const auto kind = type_of(at);
        if (kind == "identifier") {
            const auto* const name = local(text(at), ts_node_start_byte(at));
            return name == nullptr ? "?" : name->type;
        }
        if (kind == "compound_literal_expression") {
            return spelled_type(field_of(at, "type"), source_);
        }
        if (kind == "call_expression") {
            // `ns::X()`: a construction if `ns::X` proves to be a type.
            const auto callee = field_of(at, "function");
            return type_of(callee) == "qualified_identifier" ? spelled_type(callee, source_) : "?";
        }
        if (kind.ends_with("_literal") || kind == "true" || kind == "false" || kind == "null" ||
            kind == "concatenated_string") {
            return {};
        }
        if (kind != "pointer_expression" && kind != "parenthesized_expression") {
            return "?";
        }
    }
}

void Walk::call_arguments(TSNode node) {
    const auto callee = field_of(node, "function");
    if (type_of(callee) != "identifier") {
        return; // only an unqualified call looks its arguments' namespaces up
    }
    const auto list = field_of(node, "arguments");
    const auto first = arguments_.size();
    bool unknown = false;
    for (std::uint32_t i = 0; i < ts_node_named_child_count(list); ++i) {
        const auto child = ts_node_named_child(list, i);
        const auto type = type_of(child) == "comment" ? std::string_view{} : argument_type(child);
        unknown = unknown || type == "?";
        if (!type.empty() && type != "?") {
            arguments_.push_back({ts_node_start_byte(callee), type});
        }
    }
    if (unknown && arguments_.size() > first) {
        arguments_.push_back({ts_node_start_byte(callee), "?"});
    }
}

void Walk::drop_references(const std::vector<std::uint8_t>& drop) {
    const auto keep = [&](auto& column) {
        std::size_t out = 0;
        for (std::size_t r = 0; r < column.size(); ++r) {
            if (drop[r] == 0) {
                column[out++] = column[r];
            }
        }
        column.resize(out);
    };
    auto& refs = f_.refs;
    keep(refs.context);
    keep(refs.name);
    keep(refs.range);
    keep(refs.enclosing);
    keep(refs.receiver);
    keep(refs.receiver_is_path);
    keep(refs.receiver_type);
    keep(refs.receiver_via);
}

void Walk::bind_references() {
    const auto& refs = f_.refs;
    const auto& usings = f_.cpp.usings;
    std::vector<std::uint8_t> drop(refs.size());
    // `X` in `using X = int;` or `class X` in a template's parameters is what
    // the queries call a type reference: it is the declaration.
    std::vector<std::uint32_t> declared;
    declared.reserve(names_.size());
    for (const auto& name : names_) {
        declared.push_back(static_cast<std::uint32_t>(name.text.data() - source_.data()));
    }
    std::ranges::sort(declared);
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (std::ranges::binary_search(declared, refs.range[r].bytes.begin)) {
            drop[r] = 1;
            continue;
        }
        if (refs.receiver[r].length != 0 || refs.context[r] == RefContext::write) {
            continue;
        }
        const auto at = refs.range[r].bytes.begin;
        const auto* const name = local(f_.str(refs.name[r]), at);
        if (name == nullptr) {
            continue;
        }
        // A using statement further in may introduce the name instead.
        bool nearer = false;
        for (std::size_t u = 0; u < usings.size() && !nearer; ++u) {
            nearer = usings.scope_kind[u] == CppScope::block && contains(usings.scope[u], at) &&
                     usings.scope[u].begin > name->scope.begin;
        }
        if (refs.context[r] == RefContext::read && !nearer) {
            drop[r] = 1;
        } else {
            names_[static_cast<std::size_t>(name - names_.data())].used = true;
        }
    }
    drop_references(drop);
}

void Walk::finish() {
    mark_scopes(statics_, Visibility::file, f_.defs);
    bind_references();
    auto& hidden = f_.cpp.hidden;
    for (const auto& name : names_) {
        if (name.kind == CppScope::block && !name.used) {
            continue;
        }
        hidden.name.push_back(intern_(name.text));
        hidden.at.push_back(name.at);
        hidden.scope.push_back(name.scope);
        hidden.scope_kind.push_back(name.kind);
    }
    std::ranges::stable_sort(arguments_, {}, &Argument::call);
    const auto& refs = f_.refs;
    std::uint32_t r = 0;
    for (const auto& argument : arguments_) {
        while (r < refs.size() && refs.range[r].bytes.begin < argument.call) {
            ++r;
        }
        if (r < refs.size() && refs.range[r].bytes.begin == argument.call) {
            f_.cpp.argument_call.push_back(r);
            f_.cpp.argument_type.push_back(intern_(argument.type));
        }
    }
    arities_.finish(f_);
    auto& inlined = f_.cpp.inline_namespaces;
    std::ranges::sort(inlined);
    const auto dup = std::ranges::unique(inlined);
    inlined.erase(dup.begin(), dup.end());
    f_.cpp.include_once = f_.cpp.include_once || !ts_node_is_null(guard_);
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
