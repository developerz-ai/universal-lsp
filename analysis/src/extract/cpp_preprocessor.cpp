#include "cpp_preprocessor.hpp"

#include "analysis/parse/query_runner.hpp"
#include "cpp_declarators.hpp"
#include "text_scan.hpp"

#include <algorithm>
#include <numeric>
#include <string>
#include <type_traits>
#include <utility>

namespace ulsp::analysis::extract::detail {

std::string_view CppPreprocessor::text(TSNode node) const {
    return ts_node_is_null(node) ? std::string_view{} : parse::node_text(node, source_);
}

void CppPreprocessor::read(TSNode node, Act act, bool in_body) {
    const auto at = ts_node_start_byte(node);
    switch (act) {
    case Act::include:
        if (const auto path = type_of(field_of(node, Field::path));
            path != "string_literal" && path != "system_lib_string") {
            unread(ts_node_end_byte(node));
        }
        break;
    case Act::macro:
        define(node);
        break;
    case Act::directive:
        call(node);
        break;
    case Act::stray:
        stray(node, in_body);
        break;
    case Act::if_:
        regions_.open(at, source_, in_body);
        break;
    case Act::else_:
        regions_.next(at, source_);
        break;
    case Act::endif:
        if (!ts_node_is_missing(node)) { // error recovery invents one
            regions_.close(at);
        }
        break;
    case Act::condition:
        uses_.condition(node);
        break;
    default: // no line of the preprocessor
        break;
    }
}

void CppPreprocessor::define(TSNode node) {
    const auto [name, parameters] = macro_head(node);
    const auto body = uses_.define(node);
    if (text(name) != guard_) {
        const bool object = ts_node_is_null(parameters);
        const auto form = regions_.unless_defined(text(name))
                              ? (object ? MacroForm::default_object : MacroForm::default_function)
                              : (object ? MacroForm::object : MacroForm::function);
        macro(name, form, ts_node_end_byte(node), body);
        if (object && f_.language == "cpp") {
            opened(text(name), body, {ts_node_start_byte(node), ts_node_end_byte(node)});
        }
    }
    regions_.define(text(name)); // a second `#ifndef` of it is no guard
}

/// `#pragma once`, `#undef X`, `#include_next <x.h>`.
void CppPreprocessor::call(TSNode node) {
    const auto directive = text(field_of(node, Field::directive));
    const auto argument = field_of(node, Field::argument);
    if (directive.ends_with("include_next")) {
        unread(ts_node_end_byte(node));
    } else if (directive.ends_with("pragma") && text(argument).starts_with("once")) {
        cpp_.include_once = cpp_.include_once || !regions_.in_branch();
    } else if (directive.ends_with("undef") && !ts_node_is_null(argument)) {
        macro(argument, MacroForm::undefined, ts_node_end_byte(node));
        uses_.undefine(argument);
    }
}

/// A directive where the tree expects none.
void CppPreprocessor::stray(TSNode node, bool in_body) {
    const auto name = text(node);
    const auto at = ts_node_start_byte(node);
    if (name.ends_with("endif")) {
        regions_.close(at);
    } else if (name.ends_with("else") || name.find("elif") != std::string_view::npos) {
        regions_.next(at, source_);
    } else if (name.find("if") != std::string_view::npos) {
        regions_.open(at, source_, in_body);
    }
}

void CppPreprocessor::macro(TSNode name, MacroForm form, std::uint32_t end, const MacroBody& body) {
    // An `#undef` has its argument as text, a comment after it included.
    const auto spelled = ident_starting_at(source_, ts_node_start_byte(name));
    if (!spelled.empty()) {
        add(intern_(spelled), form, end, body, ts_node_start_byte(name));
    }
}

void CppPreprocessor::unread(std::uint32_t end) {
    f_.cpp_preproc_sensitive = true;
    add({}, MacroForm::unread, end, {}, kNone);
}

void CppPreprocessor::add(StrRef name, MacroForm form, std::uint32_t end, const MacroBody& body,
                          std::uint32_t at) {
    while (end > 0 && (source_[end - 1] == '\n' || source_[end - 1] == '\r')) {
        --end; // the next line may be another branch's
    }
    for (const auto& handed : body.handed) {
        cpp_.handed.macro.push_back(static_cast<std::uint32_t>(cpp_.macro.size()));
        cpp_.handed.argument.push_back(handed.argument);
        cpp_.handed.to.push_back(intern_(handed.to));
        cpp_.handed.index.push_back(handed.index);
    }
    cpp_.macro.push_back(name);
    cpp_.macro_at.push_back(end);
    cpp_.macro_form.push_back(form);
    cpp_.macro_makes.push_back(body.makes);
    macro_names_.push_back(at);
}

void CppPreprocessor::space(std::string_view name, std::string_view target, Span statement) {
    auto& out = f_.namespace_aliases.edit();
    out.name.push_back(intern_(name));
    out.target.push_back(target.empty() ? StrRef{} : intern_(target));
    out.statement.push_back(statement);
    out.scope.push_back({0, static_cast<std::uint32_t>(source_.size())});
    out.scope_kind.push_back(CppScope::file);
    spaces_ = true;
}

void CppPreprocessor::opened(std::string_view macro, const MacroBody& body, Span statement) {
    if (body.closes) {
        space("}" + std::string(macro), {}, statement);
    }
    // The library's own names are asked by one spelling, whoever writes them.
    if (body.opens.empty() || body.opens.front() == "std") {
        return;
    }
    space("{" + std::string(macro), {}, statement);
    for (const auto name : body.opens) {
        space(name, "#" + std::string(macro), statement);
    }
}

/// The macros with a line of their own and nothing around them.
void CppPreprocessor::alone(std::span<const parse::MacroSpan> macros) {
    // `LIB_BEGIN` above `int f();` is taken for a part of that, and is in front of it.
    const auto inside = [&](std::uint32_t at) {
        auto def = definition_at(f_, at);
        while (def != kNone && at < f_.defs.name_range[def].bytes.begin) {
            def = f_.defs.parent[def];
        }
        return def != kNone;
    };
    for (const auto at : macros) {
        const auto line = source_.rfind('\n', at.begin);
        const auto begin = line == std::string_view::npos ? 0 : line + 1;
        const auto before = source_.substr(begin, at.begin - begin);
        const auto after = source_.substr(at.end, source_.find('\n', at.end) - at.end);
        const auto next = after.find_first_not_of(" \t\r");
        const bool ends = next == std::string_view::npos || after.substr(next).starts_with("//") ||
                          after.substr(next).starts_with("/*");
        if (at.kind == parse::MacroSpan::Kind::word && ends &&
            before.find_first_not_of(" \t") == std::string_view::npos && !inside(at.begin)) {
            space("#" + std::string(source_.substr(at.begin, at.end - at.begin)), {},
                  {at.begin, at.end});
        }
    }
}

namespace {

/// Every reader takes the statements of a file in their order.
void sort_aliases(NamespaceAliases& aliases) {
    std::vector<std::uint32_t> order(aliases.size());
    std::iota(order.begin(), order.end(), std::uint32_t{0});
    std::ranges::stable_sort(order, {},
                             [&](std::uint32_t i) { return aliases.statement[i].begin; });
    const auto sorted = [&](auto& column) {
        std::remove_reference_t<decltype(column)> out;
        out.reserve(order.size());
        for (const auto i : order) {
            out.push_back(column[i]);
        }
        column = std::move(out);
    };
    auto& [name, target, statement, scope, scope_kind] = aliases;
    sorted(name);
    sorted(target);
    sorted(scope);
    sorted(scope_kind);
    sorted(statement);
}

} // namespace

void CppPreprocessor::finish(std::span<const parse::MacroSpan> macros) {
    if (f_.language == "cpp") {
        alone(macros);
    }
    if (spaces_) {
        sort_aliases(f_.namespace_aliases.edit());
    }
    regions_.finish(cpp_, static_cast<std::uint32_t>(source_.size()));
    std::vector<std::pair<std::uint32_t, std::uint32_t>> rows; // name start -> row
    for (std::uint32_t d = 0; d < f_.defs.size(); ++d) {
        if (f_.defs.kind[d] == DefKind::macro) {
            rows.emplace_back(f_.defs.name_range[d].bytes.begin, d);
        }
    }
    std::ranges::sort(rows);
    for (const auto name : macro_names_) {
        const auto row = std::ranges::lower_bound(rows, std::pair{name, std::uint32_t{0}});
        cpp_.macro_def.push_back(row != rows.end() && row->first == name ? row->second : kNone);
    }
    cpp_.include_once = cpp_.include_once || regions_.read_once(source_);
    f_.cpp_preproc_sensitive = f_.cpp_preproc_sensitive || disguised_directive(source_);
}

} // namespace ulsp::analysis::extract::detail
