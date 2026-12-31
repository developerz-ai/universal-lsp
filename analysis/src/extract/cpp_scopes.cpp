#include "cpp_scopes.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/time_limit.hpp"
#include "analysis/parse/tree_walk.hpp"
#include "collector_nodes.hpp"
#include "cpp_acts.hpp"
#include "cpp_arguments.hpp"
#include "cpp_arity.hpp"
#include "cpp_declarators.hpp"
#include "cpp_locals.hpp"
#include "cpp_macro_use.hpp"
#include "cpp_preprocessor.hpp"
#include "cpp_receivers.hpp"
#include "cpp_type_defaults.hpp"
#include "cpp_uses.hpp"
#include "def_attributes.hpp"
#include "interner.hpp"

#include <algorithm>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

class Walk {
public:
    Walk(FileFacts& facts, TSNode root, std::string_view source, std::pmr::memory_resource* scratch)
        : f_(facts), c_(facts.language == "c"), cpp_(facts.cpp.edit()), root_(root),
          source_(source), intern_(facts.strings, scratch), statics_(scratch), receivers_(source),
          uses_(source, c_), preprocessor_(facts, source, intern_, uses_) {
        scopes_.push_back({span_of(root), CppScope::file, 0, false});
    }

    /// `prose`: told of each node, if it is there.
    bool run(const std::stop_token& stop, ProseFinder* prose);
    void finish(std::span<const parse::MacroSpan> macros);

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
    void match_inline_namespaces();

    std::string_view text(TSNode node) const { return parse::node_text(node, source_); }

    void push(Span span, CppScope kind, std::uint32_t depth, bool awaits_parameters = false) {
        scopes_.push_back({span, kind, depth, awaits_parameters});
    }

    void variables(TSNode node);

    FileFacts& f_;
    bool c_;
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
    CppReceivers receivers_;
    CppUses uses_;
    CppPreprocessor preprocessor_;
};

bool Walk::run(const std::stop_token& stop, ProseFinder* prose) {
    const auto& acts = acts_for(ts_node_language(root_), c_);
    std::uint32_t depth = 0; // of the next node entered
    std::uint32_t seen = 0;
    return parse::walk_tree(
        root_,
        [&](TSNode node) {
            constexpr std::uint32_t poll_mask = 63; // a node may cost as much as it holds
            if ((seen++ & poll_mask) == 0 &&
                (stop.stop_requested() || parse::TimeLimit::reached())) {
                return false;
            }
            if (prose != nullptr) {
                prose->enter(node);
            }
            const auto symbol = ts_node_symbol(node);
            if (const auto act = symbol < acts.size() ? acts[symbol] : Act::none;
                act != Act::none) {
                enter(node, act, depth);
            }
            ++depth;
            return true;
        },
        [&] {
            --depth;
            if (prose != nullptr) {
                prose->leave();
            }
            while (scopes_.size() > 1 && scopes_.back().depth >= depth) {
                scopes_.pop_back();
            }
        });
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
        uses_.tagged(node);
        uses_.dependent_bases(node);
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
            for (const TSNode child : parse::named_children(node)) {
                if (type_of(child) == "storage_class_specifier" && text(child) == "static") {
                    statics_.push_back(span_of(node));
                }
            }
        }
        if (c_ && scopes_.back().kind == CppScope::file) {
            arities_.c_function(node, source_);
        }
        if (!c_ && (scopes_.back().kind != CppScope::block || act == Act::function)) {
            receivers_.declaration(node); // C has the type engine for it
        }
        if (act == Act::declaration) {
            variables(node);
            declare(node);
            break;
        }
        if (!c_) {
            arities_.definition(node);
        }
        [[fallthrough]];
    case Act::callable:
        uses_.function(node);
        push(span_of(node), CppScope::block, depth, true);
        scopes_.back().awaits_template_parameters = type_of(node) == "lambda_expression";
        break;
    case Act::declarator:
        if (!c_) {
            arities_.function(node, source_);
            address_operator(node);
        }
        break;
    case Act::capture: { // visible from the end of the list, not in the next initializer
        const auto value = field_of(node, Field::right);
        const auto list = parse::parent_of(node);
        hide(field_of(node, Field::left),
             ts_node_end_byte(type_of(list) == "lambda_capture_specifier" ? list : node), "?",
             cpp_expression(value, source_), ts_node_start_byte(value));
        break;
    }
    case Act::parameters:
        if (scopes_.back().awaits_parameters) {
            scopes_.back().awaits_parameters = false;
        } else {
            // A prototype's, or a nested declarator's: to its end, `-> decltype(n)` included.
            const auto declarator = parse::parent_of(node);
            push({ts_node_start_byte(node), ts_node_end_byte(declarator)}, CppScope::block, depth);
        }
        for (const TSNode child : parse::named_children(node)) {
            if (type_of(child) == "identifier") { // `int f(a, b) int a; {`
                hide(child, ts_node_end_byte(child), "?");
            }
        }
        break;
    case Act::template_:
        arities_.templated(node, source_);
        uses_.templated(node);
        cpp_type_defaults(node, source_, scopes_.back().span, scopes_.back().kind,
                          f_.namespace_aliases.edit(), intern_);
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
        for (const TSNode child : parse::named_children(node)) {
            if (type_of(child) == "type_identifier") {
                hide(child, ts_node_end_byte(node), "?", "="); // not yet visible in its own default
                break;
            }
        }
        break;
    case Act::type_alias:
        hide(field_of(node, Field::name), ts_node_end_byte(node), "?",
             "=" + cpp_type_text(text(field_of(node, Field::type))));
        break;
    case Act::space_alias:
        if (const auto [name, target] = alias_parts(node);
            !ts_node_is_null(name) && !ts_node_is_null(target)) {
            auto& aliases = f_.namespace_aliases.edit();
            aliases.name.push_back(intern_(text(name)));
            aliases.target.push_back(intern_(text(target)));
            aliases.statement.push_back(span_of(node));
            aliases.scope.push_back(scopes_.back().span);
            aliases.scope_kind.push_back(scopes_.back().kind);
            arities_.space_alias(text(name), text(target));
        }
        break;
    case Act::using_:
        using_statement(node);
        uses_.introduced(node);
        break;
    case Act::enum_: {
        uses_.tagged(node);
        const auto name = field_of(node, Field::name);
        // In C every enumerator is in the file's scope or the block's: nothing to say.
        if (!c_ && !ts_node_is_null(name) && !ts_node_is_null(field_of(node, Field::body)) &&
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
        uses_.call(node);
        if (!c_) {
            cpp_call_arguments(node, source_, locals_);
        }
        break;
    case Act::member:
        if (!c_) {
            receivers_.member(node);
        }
        break;
    case Act::offset_of:
        uses_.offset_of(node);
        break;
    case Act::designator:
        uses_.designator(node);
        break;
    case Act::initializer:
        uses_.initializer(node);
        break;
    case Act::include:
    case Act::macro:
    case Act::directive:
    case Act::stray:
    case Act::if_:
    case Act::else_:
    case Act::endif:
    case Act::condition:
        preprocessor_.read(node, act, scopes_.back().kind == CppScope::block);
        break;
    }
}

/// Outside functions and classes a variable may be declared here and defined
/// elsewhere, as a function may (resolve/cpp_entities.cpp).
void Walk::variables(TSNode node) {
    if (scopes_.back().kind > CppScope::anonymous) {
        return;
    }
    bool external = type_of(parse::parent_of(node)) == "linkage_specification"; // extern "C" int n;
    for (const TSNode child : parse::named_children(node)) {
        external =
            external || (type_of(child) == "storage_class_specifier" && text(child) == "extern");
    }
    auto children = parse::children(node);
    for (auto child = children.begin(); child != children.end(); ++child) {
        if (const char* const field = child.field();
            field != nullptr && std::string_view(field) == "declarator") {
            const bool defined = !external || type_of(*child) == "init_declarator";
            declared_variables(*child, [&](TSNode name) { arities_.variable(name, defined); });
        }
    }
}

void Walk::open_namespace(TSNode node, std::uint32_t depth) {
    const auto name = field_of(node, Field::name);
    const auto mark_inline = [&](TSNode parent, auto&& self) -> void {
        // Each child but the last, read once the one after it is in hand.
        TSNode child{};
        for (const TSNode next : parse::children(parent)) {
            if (!ts_node_is_null(child)) {
                if (type_of(child) == "nested_namespace_specifier") {
                    self(child, self);
                }
                // `inline namespace v1`, or `::inline v1` inside a path.
                const auto named = ts_node_eq(parent, node) ? name : next;
                if (type_of(child) == "inline" && !ts_node_is_null(named)) {
                    inlined_.push_back(ts_node_start_byte(named));
                }
            }
            child = next;
        }
        if (!ts_node_eq(parent, node) && type_of(child) == "nested_namespace_specifier") {
            self(child, self);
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
        auto& directives = f_.namespace_directives.edit();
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
    if (scopes_.back().kind == CppScope::block && type_of(node) == "declaration") {
        for (const TSNode child : parse::named_children(node)) {
            if (type_of(child) == "storage_class_specifier" && text(child) == "extern") {
                return; // `extern int count;` in a body names the one outside
            }
        }
    }
    const auto type_node = field_of(node, Field::type);
    const auto type = ts_node_is_null(type_node) ? "?" : spelled_type(type_node, source_);
    auto children = parse::children(node);
    for (auto child = children.begin(); child != children.end(); ++child) {
        const char* const field = child.field();
        if (field != nullptr && std::string_view(field) == "declarator") {
            const auto declarator = *child;
            auto one = scopes_.back().kind == CppScope::block
                           ? cpp_declared(type_node, declarator, source_)
                           : CppDeclared{};
            if (const auto over = field_of(node, Field::right); // `for (auto& s : all)`
                one.type.empty() && !ts_node_is_null(over) && text(type_node) == "auto") {
                one.type = cpp_expression(over, source_);
                one.at = ts_node_start_byte(over);
                one.type += one.type.empty() ? "" : " each";
            }
            bool variable = false;
            declared_variables(declarator, [&](TSNode by) {
                const bool local = c_ && scopes_.back().kind == CppScope::block;
                const auto name = local ? c_declared(by, type_node) : by;
                const bool whole = ts_node_eq(name, one.name) && !one.function;
                hide(name, at == kNone ? ts_node_end_byte(name) : at, type,
                     whole ? one.type : std::string{}, one.at);
                variable = true;
            });
            if (!variable && one.function && scopes_.back().kind == CppScope::block) {
                const auto after = ts_node_end_byte(one.name);
                if (!c_ && cpp_object(one.name)) {
                    hide(one.name, after, type, std::move(one.type), one.at);
                    continue;
                }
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
    const bool member = scope->kind == CppScope::type && !befriended(declarator, scope->span.begin);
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

void Walk::match_inline_namespaces() {
    std::ranges::sort(inlined_);
    for (std::uint32_t d = 0; d < f_.defs.size(); ++d) {
        if (f_.defs.kind[d] == DefKind::module &&
            std::ranges::binary_search(inlined_, f_.defs.name_range[d].bytes.begin)) {
            cpp_.inline_namespaces.push_back(d);
        }
    }
}

void Walk::finish(std::span<const parse::MacroSpan> macros) {
    mark_scopes(statics_, Visibility::file, f_.defs);
    preprocessor_.finish(macros);
    uses_.prefixes(macros);
    uses_.insert(f_, intern_); // rows come and go here: the tables below hold their numbers
    uses_.finish(f_, intern_, preprocessor_.guard());
    if (!c_) {
        uses_.typed([&](std::uint32_t at, const std::string& on) { receivers_.member(at, on); });
    }
    receivers_.read(locals_);
    locals_.finish(f_, intern_, source_);
    receivers_.finish(f_, intern_, locals_);
    uses_.given(f_, intern_);
    arities_.finish(f_);
    match_inline_namespaces();
}

} // namespace

bool cpp_scopes_into(FileFacts& facts, TSNode root, std::string_view source,
                     std::span<const parse::MacroSpan> macros, ProseFinder* prose,
                     const std::stop_token& stop, std::pmr::memory_resource* scratch) {
    Walk walk(facts, root, source, scratch);
    if (!walk.run(stop, prose)) {
        return false;
    }
    walk.finish(macros);
    return true;
}

} // namespace ulsp::analysis::extract::detail
