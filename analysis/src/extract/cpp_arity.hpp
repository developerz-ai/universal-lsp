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
    };

    std::vector<Call> calls_;
    std::vector<Function> functions_;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_ARITY_HPP
