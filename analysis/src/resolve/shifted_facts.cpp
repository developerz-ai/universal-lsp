#include "shifted_facts.hpp"

#include <algorithm>
#include <optional>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

using extract::Range;
using extract::Span;
using extract::StrRef;

/// Pairs of offsets, before and after. They keep their order when each is
/// where it was or moved by one common distance, the moved ones behind.
class Shift {
public:
    void at(std::uint32_t before, std::uint32_t after) {
        if (before == after) {
            last_kept_ = std::max(last_kept_, std::uint64_t{before} + 1);
            return;
        }
        const auto by = std::int64_t{after} - std::int64_t{before};
        one_distance_ = one_distance_ && (!by_ || *by_ == by);
        by_ = by;
        first_moved_ = std::min({first_moved_, std::uint64_t{before}, std::uint64_t{after}});
    }

    bool keeps_order() const { return one_distance_ && last_kept_ <= first_moved_; }

private:
    std::optional<std::int64_t> by_;
    bool one_distance_ = true;
    std::uint64_t last_kept_ = 0; // one past it
    std::uint64_t first_moved_ = ~std::uint64_t{0};
};

/// Compares two files column by column. Every table is taken apart by a
/// structured binding: a column added to FileFacts does not compile here until
/// it is compared or left out on purpose.
class Comparison {
public:
    Comparison(const extract::FileFacts& before, const extract::FileFacts& after)
        : before_(before), after_(after), same_pool_(before.strings == after.strings) {}

    bool files();

private:
    template <class T>
    static bool same(const std::vector<T>& a, const std::vector<T>& b) {
        return a == b;
    }

    /// By text: a doc comment, or the cache, lays out another string pool.
    bool same(const std::vector<StrRef>& a, const std::vector<StrRef>& b) const {
        return std::ranges::equal(a, b, [&](StrRef x, StrRef y) {
            return (same_pool_ && x.offset == y.offset && x.length == y.length) ||
                   before_.str(x) == after_.str(y);
        });
    }

    bool moved(const std::vector<std::uint32_t>& a, const std::vector<std::uint32_t>& b) {
        for (std::size_t i = 0; a.size() == b.size() && i < a.size(); ++i) {
            if (a[i] != extract::kNone || b[i] != extract::kNone) { // no place: it cannot move
                shift_.at(a[i], b[i]);
            }
        }
        return a.size() == b.size();
    }

    bool moved(const std::vector<Span>& a, const std::vector<Span>& b) {
        for (std::size_t i = 0; a.size() == b.size() && i < a.size(); ++i) {
            if (a[i] == Span{} && b[i] == Span{}) {
                continue; // no place: it cannot move
            }
            shift_.at(a[i].begin, b[i].begin);
            if (a[i].end != extract::kNone || b[i].end != extract::kNone) { // the file's end
                shift_.at(a[i].end, b[i].end);
            }
        }
        return a.size() == b.size();
    }

    bool moved(const std::vector<Range>& a, const std::vector<Range>& b) {
        for (std::size_t i = 0; a.size() == b.size() && i < a.size(); ++i) {
            shift_.at(a[i].bytes.begin, b[i].bytes.begin);
            shift_.at(a[i].bytes.end, b[i].bytes.end);
        }
        return a.size() == b.size();
    }

    /// Python: an indented statement may not run (extract::TopBinding::sure).
    static bool columns(const std::vector<Range>& a, const std::vector<Range>& b) {
        return std::ranges::equal(a, b, {}, &Range::start_col, &Range::start_col);
    }

    bool defs(const extract::Defs& a, const extract::Defs& b);
    bool refs(const extract::Refs& a, const extract::Refs& b);
    bool imports(const extract::Imports& a, const extract::Imports& b);
    bool cpp(const extract::CppFacts& a, const extract::CppFacts& b);
    bool bindings(const extract::Bindings& a, const extract::Bindings& b);

    const extract::FileFacts& before_;
    const extract::FileFacts& after_;
    bool same_pool_;
    Shift shift_;
};

bool Comparison::defs(const extract::Defs& a, const extract::Defs& b) {
    const auto& [kind, name, qualified, range, name_range, signature, doc, visibility, modifiers,
                 parent, ordinal, type, parameters, block, receiver, csharp_identity] = a;
    // `doc` is text to show, no part of any lookup. Where a head ends against the end
    // of its definition is: a Rust `mod a;` is a file, `mod a {}` is not (rust_out_of_line).
    static_cast<void>(doc);
    return same(kind, b.kind) && same(name, b.name) && same(qualified, b.qualified_name) &&
           same(visibility, b.visibility) && same(modifiers, b.modifiers) &&
           same(parent, b.parent) && same(ordinal, b.ordinal) && same(type, b.type) &&
           same(parameters, b.parameters) && same(receiver, b.receiver) && moved(range, b.range) &&
           moved(name_range, b.name_range) && moved(signature, b.signature) &&
           moved(block, b.block) && same(csharp_identity, b.csharp_identity);
}

bool Comparison::refs(const extract::Refs& a, const extract::Refs& b) {
    const auto& [context, name, range, enclosing, keyword_labels, keyword_calls, receiver, is_path,
                 receiver_type, receiver_via, guarded, mixin, csharp_identity] = a;
    return same(context, b.context) && same(name, b.name) && same(enclosing, b.enclosing) &&
           same(keyword_labels, b.keyword_labels) && same(keyword_calls, b.keyword_calls) &&
           same(receiver, b.receiver) && same(is_path, b.receiver_is_path) &&
           same(receiver_type, b.receiver_type) && same(receiver_via, b.receiver_via) &&
           same(guarded, b.guarded) && same(mixin, b.mixin) && moved(range, b.range) &&
           same(csharp_identity, b.csharp_identity);
}

bool Comparison::imports(const extract::Imports& a, const extract::Imports& b) {
    const auto& [spec, range, first_bound, bound_count, bound_names, exported_names, reexport,
                 conditional, restriction, visible, bound_visible, project_wide] = a;
    return same(spec, b.spec) && same(first_bound, b.first_bound) &&
           same(bound_count, b.bound_count) && same(bound_names, b.bound_names) &&
           same(exported_names, b.exported_names) && same(reexport, b.reexport) &&
           same(conditional, b.conditional) && same(restriction, b.restriction) &&
           same(project_wide, b.project_wide) && moved(visible, b.visible) &&
           moved(bound_visible, b.bound_visible) && moved(range, b.range);
}

bool Comparison::cpp(const extract::CppFacts& a, const extract::CppFacts& b) {
    const auto& [usings, hidden, macro, macro_at, macro_form, macro_def, macro_makes, handed,
                 conditionals, condition, inline_namespaces, argument_call, argument_type, given,
                 angled, include_once] = a;
    const auto& [handing, handed_argument, handed_to, handed_index] = handed;
    const auto& [given_ref, given_to, given_index] = given;
    const auto& [path, statement, scope, scope_kind, enumerators] = usings;
    const auto& [hidden_name, hidden_at, hidden_scope, hidden_kind, hidden_type] = hidden;
    return same(path, b.usings.path) && same(scope_kind, b.usings.scope_kind) &&
           same(enumerators, b.usings.enumerators) && moved(statement, b.usings.statement) &&
           moved(scope, b.usings.scope) && same(hidden_name, b.hidden.name) &&
           same(hidden_kind, b.hidden.scope_kind) && same(hidden_type, b.hidden.type) &&
           moved(hidden_at, b.hidden.at) && moved(hidden_scope, b.hidden.scope) &&
           same(macro, b.macro) && moved(macro_at, b.macro_at) && same(macro_form, b.macro_form) &&
           same(macro_def, b.macro_def) && same(macro_makes, b.macro_makes) &&
           same(handing, b.handed.macro) && same(handed_argument, b.handed.argument) &&
           same(handed_to, b.handed.to) && same(handed_index, b.handed.index) &&
           same(given_ref, b.given.ref) && same(given_to, b.given.to) &&
           same(given_index, b.given.index) && moved(conditionals, b.conditionals) &&
           same(condition, b.condition) && same(inline_namespaces, b.inline_namespaces) &&
           same(argument_call, b.argument_call) && same(argument_type, b.argument_type) &&
           same(angled, b.angled) && include_once == b.include_once;
}

bool Comparison::bindings(const extract::Bindings& a, const extract::Bindings& b) {
    const auto& [name, type, scope, at, region] = a;
    return same(name, b.name) && same(type, b.type) && same(scope, b.scope) && moved(at, b.at) &&
           moved(region, b.region);
}

bool Comparison::files() {
    const auto& a = before_;
    const auto& b = after_;
    const auto& [language, package, strings, defs_a, refs_a, params, imports_a, directives, aliases,
                 cpp_a, arity, literals, tests, routes, bindings_a, code_spans, macro_blocks,
                 macro_names, given, snippets, snippet_languages, partial, syntax_errors, unparsed,
                 preproc_sensitive, skip] = a;
    // Markdown code spans are searched, never resolved, and so are literals but for what those of
    // Python say of a module (extract::says_of_a_module).
    static_cast<void>(strings); // through every StrRef
    static_cast<void>(code_spans);
    const auto& [owner, param_name, param_span, keyword] = params;
    const auto& [directive, statement, scope, scope_kind] = *directives;
    const auto& [alias, target, alias_statement, alias_scope, alias_kind] = *aliases;
    const auto& [test_kind, test_name, test_range, test_def] = tests;
    const auto& [route_def, handler, controller, action, exact] = *routes;
    const auto& [given_text, given_macro, given_outer] = *given;
    const auto& [call, passed, function, least, most, taken, bare, shape] = *arity;
    return language == b.language && package == b.package && partial == b.partial &&
           syntax_errors == b.syntax_errors && unparsed == b.unparsed &&
           preproc_sensitive == b.cpp_preproc_sensitive && skip == b.skip &&
           (language != "python" ||
            (columns(defs_a.range, b.defs.range) && columns(imports_a.range, b.imports.range) &&
             same(literals.label, b.literals.label) && same(literals.value, b.literals.value) &&
             moved(literals.range, b.literals.range))) &&
           defs(defs_a, b.defs) && moved(macro_blocks, b.macro_blocks) &&
           same(macro_names, b.macro_names) && moved(given_text, b.given->text) &&
           same(given_macro, b.given->macro) && same(given_outer, b.given->outer) &&
           moved(snippets, b.snippets) && same(snippet_languages, b.snippet_languages) &&
           refs(refs_a, b.refs) && imports(imports_a, b.imports) && cpp(*cpp_a, *b.cpp) &&
           same(call, b.arity->call) && same(passed, b.arity->passed) &&
           same(function, b.arity->function) && same(least, b.arity->least) &&
           same(most, b.arity->most) && same(taken, b.arity->parameters) &&
           same(bare, b.arity->bare) && same(shape, b.arity->shape) &&
           bindings(bindings_a, b.bindings) && same(owner, b.params.owner) &&
           same(param_name, b.params.name) && same(keyword, b.params.keyword) &&
           moved(param_span, b.params.span) && same(directive, b.namespace_directives->name) &&
           same(scope_kind, b.namespace_directives->scope_kind) &&
           moved(statement, b.namespace_directives->statement) &&
           moved(scope, b.namespace_directives->scope) && same(alias, b.namespace_aliases->name) &&
           same(target, b.namespace_aliases->target) &&
           same(alias_kind, b.namespace_aliases->scope_kind) &&
           moved(alias_statement, b.namespace_aliases->statement) &&
           moved(alias_scope, b.namespace_aliases->scope) && same(test_kind, b.tests.kind) &&
           same(test_name, b.tests.name) && same(test_def, b.tests.def) &&
           moved(test_range, b.tests.range) && same(route_def, b.routes->def) &&
           same(handler, b.routes->handler) && same(controller, b.routes->controller) &&
           same(action, b.routes->action) && same(exact, b.routes->exact) && shift_.keeps_order();
}

} // namespace

bool only_shifted(const extract::FileFacts& before, const extract::FileFacts& after) {
    return Comparison(before, after).files();
}

} // namespace ulsp::analysis::resolve
