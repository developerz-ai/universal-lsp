#include "cpp_preprocessor.hpp"

#include "analysis/parse/query_runner.hpp"
#include "cpp_declarators.hpp"
#include "text_scan.hpp"

#include <algorithm>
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

void CppPreprocessor::finish() {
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
