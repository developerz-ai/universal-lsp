// How many arguments C++ calls pass and C++ functions take, for overloads.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_ARITY_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_ARITY_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// Collects per node during the scope walk; `finish` ties what it has to the
/// file's final definition and reference rows. A count the syntax does not
/// settle (a pack, an error between the parentheses) is left out; an `#if`
/// between them leaves the least a function needs.
class CppArities {
public:
    /// A `call_expression`.
    void call(TSNode node);
    /// A `function_declarator`.
    void function(TSNode node, std::string_view source);
    /// A `function_definition`.
    void definition(TSNode node);
    /// A C declaration or definition of a function, and nothing else.
    void c_function(TSNode node, std::string_view source);
    /// A `template_declaration`.
    void templated(TSNode node, std::string_view source);
    void finish(FileFacts& facts);

private:
    struct Call {
        std::uint32_t name; // the callee name's first byte
        std::uint8_t passed;
    };

    struct Function {
        std::uint32_t name;
        std::uint8_t least;
        std::uint8_t most;
        std::uint32_t parameters;
        std::vector<std::string> types;
        std::uint8_t qualifiers = 0;
        std::vector<std::uint32_t> offsets;
    };

    std::vector<Call> calls_;
    std::vector<Function> functions_;

    struct Template {
        std::uint32_t name;
        std::string head;
        bool simple;
    };

    /// Name starts of the functions defined, of those under a `template` with
    /// its head, and of C's `static` ones.
    std::vector<std::uint32_t> defined_;
    std::vector<Template> templated_;
    std::vector<std::uint32_t> internal_;
};

/// The functions of a C file, for the same tables. C has no scopes to walk: its
/// functions are declared at the top, in `#if`s and in `extern "C"`.
void c_functions_into(FileFacts& facts, TSNode root, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_ARITY_HPP
