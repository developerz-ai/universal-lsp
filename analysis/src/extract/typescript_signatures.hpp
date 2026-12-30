// What a TypeScript definition is called with, as far as names say it (Defs::parameters): the
// types its parameters take, and for a type how a value of it is called.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_TYPESCRIPT_SIGNATURES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_TYPESCRIPT_SIGNATURES_HPP

#include <tree_sitter/api.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// `(Deps,,Array<Rule>)`: what each parameter of `definition` takes, where one name says it;
/// empty where none does. What a function is, `()<Ctx,Next>`, says what it is called with
/// (extract::kFunctionType), and `|<Handler,Middleware>` that it is one of two (kOneOf). An
/// interface with several call signatures takes in each place what any of them does. Of a type
/// that is another one, that one: `(:Handler<=>)` (kCalledAs).
/// What is written in place is counted from `at`, where the definition's name is (kInPlace).
std::string typescript_parameters(TSNode definition, std::string_view source, std::uint32_t at);

/// `is:OpenDesk` of a function that says so of what it is given, `d is OpenDesk`, or that it throws
/// where it is not, `asserts d is OpenDesk` (kTellsType). Empty for any other, and where no name
/// says the type.
std::string typescript_guard(TSNode definition, std::string_view source);

/// `Till .` of `type Till = typeof Till`: that name itself (extract::name_itself). Empty for any
/// other alias.
std::string typescript_typeof(TSNode definition, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_TYPESCRIPT_SIGNATURES_HPP
