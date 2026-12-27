// Which C and C++ syntax nodes the scope walk (cpp_scopes.cpp) stops at.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_ACTS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_ACTS_HPP

#include <tree_sitter/api.h>

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// What the walk does at a node, by its type.
enum class Act : std::uint8_t {
    none,
    space,
    type,
    block,
    range_for,  // a block its variable is declared in
    callable,   // a block its own parameter list belongs to
    capture,    // `[s = f()]`: a variable of the lambda
    declarator, // a function's: its name and parameters
    parameters,
    template_, // a block its own template parameters belong to
    template_parameters,
    function, // a callable that can be `static`
    declaration,
    type_parameter,
    type_alias,
    space_alias,
    using_,
    enum_,
    call,
    member,      // `s.x`, called or not
    offset_of,   // `offsetof(S, x)`
    designator,  // `.x` of `{.x = 1}`
    initializer, // `x_` of `S() : x_(1)`
    condition,   // of an `#if`: what the preprocessor asks about
    include,
    macro,
    directive,
    if_,
    else_,
    endif,
    stray,
};

inline constexpr std::pair<std::string_view, Act> kActs[]{
    {"namespace_definition", Act::space},
    {"class_specifier", Act::type},
    {"struct_specifier", Act::type},
    {"union_specifier", Act::type},
    {"compound_statement", Act::block},
    {"template_declaration", Act::template_},
    {"template_parameter_list", Act::template_parameters},
    {"for_statement", Act::block},
    {"for_range_loop", Act::range_for},
    {"if_statement", Act::block},
    {"while_statement", Act::block},
    {"switch_statement", Act::block},
    {"lambda_expression", Act::callable},
    {"lambda_capture_initializer", Act::capture},
    {"catch_clause", Act::callable},
    {"function_definition", Act::function},
    {"function_declarator", Act::declarator},
    {"operator_cast", Act::declarator}, // `operator bool() const`
    {"parameter_list", Act::parameters},
    {"declaration", Act::declaration},
    {"field_declaration", Act::declaration},
    {"parameter_declaration", Act::declaration},
    {"optional_parameter_declaration", Act::declaration},
    {"variadic_parameter_declaration", Act::declaration},
    {"type_parameter_declaration", Act::type_parameter},
    {"optional_type_parameter_declaration", Act::type_parameter},
    {"variadic_type_parameter_declaration", Act::type_parameter},
    {"alias_declaration", Act::type_alias},
    {"namespace_alias_definition", Act::space_alias},
    {"using_declaration", Act::using_},
    {"enum_specifier", Act::enum_},
    {"call_expression", Act::call},
    {"field_expression", Act::member},
    {"offsetof_expression", Act::offset_of},
    {"field_designator", Act::designator},
    {"field_initializer", Act::initializer},
    {"preproc_if", Act::condition},
    {"preproc_ifdef", Act::condition},
    {"preproc_elif", Act::condition},
    {"preproc_elifdef", Act::condition},
    {"preproc_include", Act::include},
    {"preproc_def", Act::macro},
    {"preproc_function_def", Act::macro},
    {"preproc_call", Act::directive},
    // The directives themselves: an error can end the node of an `#if` early.
    {"#if", Act::if_},
    {"#ifdef", Act::if_},
    {"#ifndef", Act::if_},
    {"#elif", Act::else_},
    {"#elifdef", Act::else_},
    {"#elifndef", Act::else_},
    {"#else", Act::else_},
    {"#endif", Act::endif},
    {"preproc_directive", Act::stray},
};

/// Symbol id -> act: the walk visits every node, so no string is compared there.
inline std::vector<Act> acts_of(const TSLanguage* language) {
    std::vector<Act> out(ts_language_symbol_count(language), Act::none);
    for (std::uint32_t s = 0; s < out.size(); ++s) {
        const std::string_view name = ts_language_symbol_name(language, static_cast<TSSymbol>(s));
        const auto* const at =
            std::ranges::find(kActs, name, &std::pair<std::string_view, Act>::first);
        out[s] = at == std::end(kActs) ? Act::none : at->second;
    }
    return out;
}

/// The node type -> act table of each of the two grammars, made once.
inline const std::vector<Act>& acts_for(const TSLanguage* language, bool c) {
    if (c) {
        static const std::vector<Act> acts = acts_of(language);
        return acts;
    }
    static const std::vector<Act> acts = acts_of(language);
    return acts;
}

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_ACTS_HPP
