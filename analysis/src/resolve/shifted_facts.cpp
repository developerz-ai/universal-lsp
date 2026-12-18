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
            shift_.at(a[i].begin, b[i].begin);
            shift_.at(a[i].end, b[i].end);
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
                 parent, ordinal, type, static_parameters] = a;
    // `signature` and `doc` are text to show, no part of any lookup.
    static_cast<void>(signature);
    static_cast<void>(doc);
    return same(kind, b.kind) && same(name, b.name) && same(qualified, b.qualified_name) &&
           same(visibility, b.visibility) && same(modifiers, b.modifiers) &&
           same(parent, b.parent) && same(ordinal, b.ordinal) && same(type, b.type) &&
           same(static_parameters, b.static_parameters) && moved(range, b.range) &&
           moved(name_range, b.name_range);
}

bool Comparison::refs(const extract::Refs& a, const extract::Refs& b) {
    const auto& [context, name, range, enclosing, keyword_labels, keyword_calls, receiver, is_path,
                 receiver_type, receiver_via] = a;
    return same(context, b.context) && same(name, b.name) && same(enclosing, b.enclosing) &&
           same(keyword_labels, b.keyword_labels) && same(keyword_calls, b.keyword_calls) &&
           same(receiver, b.receiver) && same(is_path, b.receiver_is_path) &&
           same(receiver_type, b.receiver_type) && same(receiver_via, b.receiver_via) &&
           moved(range, b.range);
}

bool Comparison::imports(const extract::Imports& a, const extract::Imports& b) {
    const auto& [spec, range, first_bound, bound_count, bound_names, reexport, until] = a;
    return same(spec, b.spec) && same(first_bound, b.first_bound) &&
           same(bound_count, b.bound_count) && same(bound_names, b.bound_names) &&
           same(reexport, b.reexport) && moved(until, b.visible_until) && moved(range, b.range);
}

bool Comparison::cpp(const extract::CppFacts& a, const extract::CppFacts& b) {
    const auto& [usings, hidden, macro, macro_at, conditionals, condition, inline_namespaces,
                 template_definition, template_kinds, template_parameter_owner,
                 template_parameter_index, template_parameter_name, template_default_owner,
                 template_default_parameter, template_default_type, member_alias_owner,
                 member_alias_name, member_alias_target, argument_call, argument_type,
                 parameter_owner, parameter_type, parameter_offset, arity, angled, include_once] =
        a;
    const auto& [call, passed, function, least, most, parameters, shape] = arity;
    const auto& [path, statement, scope, scope_kind, enumerators] = usings;
    const auto& [hidden_name, hidden_at, hidden_scope, hidden_kind] = hidden;
    return same(path, b.usings.path) && same(scope_kind, b.usings.scope_kind) &&
           same(enumerators, b.usings.enumerators) && moved(statement, b.usings.statement) &&
           moved(scope, b.usings.scope) && same(hidden_name, b.hidden.name) &&
           same(hidden_kind, b.hidden.scope_kind) && moved(hidden_at, b.hidden.at) &&
           moved(hidden_scope, b.hidden.scope) && same(macro, b.macro) &&
           moved(macro_at, b.macro_at) && moved(conditionals, b.conditionals) &&
           same(condition, b.condition) && same(inline_namespaces, b.inline_namespaces) &&
           same(template_definition, b.template_definition) &&
           same(template_kinds, b.template_kinds) &&
           same(template_parameter_owner, b.template_parameter_owner) &&
           same(template_parameter_index, b.template_parameter_index) &&
           same(template_parameter_name, b.template_parameter_name) &&
           same(template_default_owner, b.template_default_owner) &&
           same(template_default_parameter, b.template_default_parameter) &&
           same(template_default_type, b.template_default_type) &&
           same(member_alias_owner, b.member_alias_owner) &&
           same(member_alias_name, b.member_alias_name) &&
           same(member_alias_target, b.member_alias_target) &&
           same(argument_call, b.argument_call) && same(argument_type, b.argument_type) &&
           same(parameter_owner, b.parameter_owner) && same(parameter_type, b.parameter_type) &&
           moved(parameter_offset, b.parameter_offset) && same(call, b.arity.call) &&
           same(passed, b.arity.passed) && same(function, b.arity.function) &&
           same(least, b.arity.least) && same(most, b.arity.most) &&
           same(parameters, b.arity.parameters) && same(shape, b.arity.shape) &&
           same(angled, b.angled) && include_once == b.include_once;
}

bool Comparison::bindings(const extract::Bindings& a, const extract::Bindings& b) {
    const auto& [name, type, scope, at, cpp_cv, region] = a;
    return same(name, b.name) && same(type, b.type) && same(scope, b.scope) && moved(at, b.at) &&
           same(cpp_cv, b.cpp_cv) && moved(region, b.region);
}

bool Comparison::files() {
    const auto& a = before_;
    const auto& b = after_;
    const auto& [language, package, strings, defs_a, refs_a, params, imports_a, directives, aliases,
                 cpp_a, literals, tests, bindings_a, code_spans, partial, syntax_errors, unparsed,
                 preproc_sensitive, skip] = a;
    // Literals and Markdown code spans are searched, never resolved.
    static_cast<void>(strings); // through every StrRef
    static_cast<void>(literals);
    static_cast<void>(code_spans);
    const auto& [owner, param_name, param_span, keyword] = params;
    const auto& [directive, statement, scope, scope_kind] = directives;
    const auto& [alias, target, alias_statement, alias_scope, alias_kind] = aliases;
    const auto& [test_kind, test_name, test_range, test_def] = tests;
    return language == b.language && package == b.package && partial == b.partial &&
           syntax_errors == b.syntax_errors && unparsed == b.unparsed &&
           preproc_sensitive == b.cpp_preproc_sensitive && skip == b.skip && defs(defs_a, b.defs) &&
           refs(refs_a, b.refs) && imports(imports_a, b.imports) && cpp(*cpp_a, *b.cpp) &&
           bindings(bindings_a, b.bindings) && same(owner, b.params.owner) &&
           same(param_name, b.params.name) && same(keyword, b.params.keyword) &&
           moved(param_span, b.params.span) && same(directive, b.namespace_directives.name) &&
           same(scope_kind, b.namespace_directives.scope_kind) &&
           moved(statement, b.namespace_directives.statement) &&
           moved(scope, b.namespace_directives.scope) && same(alias, b.namespace_aliases.name) &&
           same(target, b.namespace_aliases.target) &&
           same(alias_kind, b.namespace_aliases.scope_kind) &&
           moved(alias_statement, b.namespace_aliases.statement) &&
           moved(alias_scope, b.namespace_aliases.scope) && same(test_kind, b.tests.kind) &&
           same(test_name, b.tests.name) && same(test_def, b.tests.def) &&
           moved(test_range, b.tests.range) && shift_.keeps_order();
}

} // namespace

bool only_shifted(const extract::FileFacts& before, const extract::FileFacts& after) {
    return Comparison(before, after).files();
}

} // namespace ulsp::analysis::resolve
