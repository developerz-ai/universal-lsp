// Julia: a method is mostly written with the type that it gives, the types that it takes or both,
// `f(x::T)::Int where T = 1`, and a struct's field with a type, a value or neither.
#include "analysis/extract/vocabulary.hpp"
#include "edge_cases.hpp"
#include "support.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;
using Names = std::vector<std::string>;

/// `function Shop.open` of each definition; what code runs without its name has a `!`.
Names definitions(const std::string& source) {
    const auto f = test::extract("julia", source);
    Names out;
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        const bool implicit = (f.defs.modifiers[d] & extract::modifier::implicit) != 0;
        out.push_back(std::string(extract::to_string(f.defs.kind[d])) + " " +
                      std::string(f.str(f.defs.qualified_name[d])) + (implicit ? "!" : ""));
    }
    return out;
}

TEST(JuliaDefinitions, AFunctionSaysWhatItGivesAndForWhichTypes) {
    for (const std::string head : {"open(t)", "open(t::T)::Int", "open(t::T) where T",
                                   "open(t::T) where {T<:Till}", "open(t::T)::Int where T"}) {
        EXPECT_EQ(definitions(head + " = 1\n"), Names{"function open"}) << head;
        EXPECT_EQ(definitions("function " + head + "\n    1\nend\n"), Names{"function open"})
            << head;
        EXPECT_EQ(definitions("Base." + head + " = 1\n"), Names{"function open!"}) << head;
    }
}

TEST(JuliaDefinitions, AnOperatorIsOne) {
    for (const std::string head : {"+(a, b)", "+(a::Till, b::Till)::Till",
                                   "Base.:+(a::Till, b::Till)::Till", "Base.:+(a::T, b) where T"}) {
        EXPECT_EQ(definitions(head + " = a\n"), Names{"function +!"}) << head;
        EXPECT_EQ(definitions("function " + head + "\n    a\nend\n"), Names{"function +!"}) << head;
    }
}

TEST(JuliaDefinitions, NoneIsWhatIsGivenAValue) {
    EXPECT_EQ(definitions("x::Int = 2\nopen(t)[1] = 2\nopen(t).side = 2\nopen(t)::Int\n"), Names{});
}

TEST(JuliaDefinitions, AFieldNeedsNoType) {
    EXPECT_EQ(definitions("mutable struct Till\n    side\n    const top::Int\n    low::Int; deep\n"
                          "    Till() = new(1)\nend\n"),
              (Names{"struct Till", "field Till.side", "field Till.top", "field Till.low",
                     "field Till.deep", "function Till.Till"}));
    EXPECT_EQ(definitions("Base.@kwdef struct Till\n    side::Int = 1\n    top = 2\nend\n"),
              (Names{"struct Till", "field Till.side", "field Till.top"}));
    EXPECT_EQ(definitions("const LIMIT::Int = 3\nabstract type Shape{T} end\n"
                          "abstract type Low{T} <: Shape{T} end\n"),
              (Names{"constant LIMIT", "type Shape", "type Low"}));
}

class JuliaTypes : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(JuliaTypes, AreUsed) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

EdgeCase use(const char* what, const std::string& text, const std::string& from) {
    return {what,
            {{"shop.jl", "abstract type Till{T} end\n" + text + "\n"}},
            "shop.jl:" + from,
            "shop.jl:Till",
            "certain"};
}

INSTANTIATE_TEST_SUITE_P(
    InBraces, JuliaTypes,
    ::testing::Values(use("a list of them", "all(ts::Vector{Till}) = ts", "all"),
                      use("one of two", "all(t::Union{Till,Nothing}) = t", "all"),
                      use("one of a kind", "all(t::Till{Int}) = t", "all"),
                      use("the most that a type may be", "all(t::T) where {T<:Till} = t", "all"),
                      use("without braces", "all(t::T) where T<:Till = t", "all"),
                      use("that of a struct's", "struct Row{T<:Till}\n    t::T\nend", "Row"),
                      use("a base with one", "struct Low{T} <: Till{T}\nend", "Low")));

} // namespace
