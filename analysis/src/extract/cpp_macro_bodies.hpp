// The names a `#define` spells in its body. The grammar reads a body as one
// piece of text, so they are found by lexing it: calls, uses, members, paths.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_MACRO_BODIES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_MACRO_BODIES_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

struct MacroUse {
    Span at;
    RefContext context = RefContext::read;
    /// What stands before the name, as Refs::receiver has it: `a::b` of
    /// `a::b::f`, `?` for `x->f`, and `struct` of `struct node`.
    std::string receiver = {};
    bool path = false;
    /// `F`, when the name starts its argument `index`; else empty.
    std::string_view given_to = {};
    std::uint8_t index = 0;
};

struct MacroBody {
    /// The names in it, but for the macro's own parameters, keywords, what `#` and `##`
    /// make another name of, and what the body itself declares.
    std::vector<MacroUse> uses;
    /// CppFacts::macro_makes.
    std::uint32_t makes = 0;

    struct Handed {
        std::uint8_t argument;
        std::string_view to;
        std::uint8_t index;
    };

    /// CppFacts::handed.
    std::vector<Handed> handed;

    /// The namespaces it opens and leaves open: `lib` and `v1` of
    /// `namespace lib { inline namespace v1 {`. None when the first is inline, which
    /// nobody has to name.
    std::vector<std::string_view> opens = {};
    /// It closes a block it does not open: `} }`.
    bool closes = false;
};

/// The end of the directive around `at`: of its last line, a backslash and a
/// block comment carrying it on.
std::uint32_t directive_end(std::string_view source, std::uint32_t at);

/// What source[body) does with names and with its `parameters`, `__VA_ARGS__` among
/// them; `variadic`: the last takes every further argument.
MacroBody macro_body(std::string_view source, Span body,
                     std::span<const std::string_view> parameters, bool variadic);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_MACRO_BODIES_HPP
