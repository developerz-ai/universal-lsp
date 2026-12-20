// What the walk notes for the certain-only diagnostics, read once it is done
// (diagnostics.cpp).
#ifndef ULSP_ANALYSIS_SRC_TYPES_CHECKS_HPP
#define ULSP_ANALYSIS_SRC_TYPES_CHECKS_HPP

#include "analysis/types/infer.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ulsp::analysis::types::detail {

/// How many arguments a declared function takes. `known` is false when the
/// count is not certain: a rest or keyword-only parameter, a second
/// declaration (an overload), a reassignment.
struct Arity {
    std::uint32_t min = 0;
    std::uint32_t max = 0;
    bool known = true;
};

/// `f(a, b)`: checked, once the walk is done, against the arity `f`'s
/// binding still has (a later rebinding leaves it unknown).
struct FunctionCall {
    std::uint32_t function = 0;
    std::uint32_t argc = 0;
    extract::Span span;
    std::string name;
};

/// `x.m(a, b)`: checked against m's arity once x's type is solved.
struct MethodCall {
    TermId receiver = 0;
    Sym member = 0;
    std::uint32_t argc = 0;
    extract::Span span;
};

/// What the walk leaves for diagnostics (diagnostics.cpp).
struct Checks {
    /// One per declared function binding; `known` false once it is rebound
    /// or declared again.
    std::vector<Arity> functions;
    std::vector<FunctionCall> function_calls;
    std::vector<MethodCall> method_calls;
    /// (class << 33 | static << 32 | member) -> the method's arity.
    FlatMap<std::uint64_t, Arity> methods;
    /// Classes with a member the rules do not describe (an index
    /// signature): any member may exist.
    FlatSet<Sym> open_classes;
};

inline std::uint64_t method_key(Sym klass, bool is_static, Sym member) {
    return (std::uint64_t{klass} << 33U) | (std::uint64_t{is_static ? 1U : 0U} << 32U) | member;
}

// diagnostics.cpp
std::string arity_message(std::string_view name, const Arity& arity, std::uint32_t argc);
/// After solving: `checks` and the solved types as diagnostics, in span order.
void check(const Checks& checks, Solver& solver, const TypeRules& rules,
           std::vector<TypeDiagnostic>& out);

} // namespace ulsp::analysis::types::detail

#endif // ULSP_ANALYSIS_SRC_TYPES_CHECKS_HPP
