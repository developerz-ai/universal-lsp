#include "analysis/extract/file_facts.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

namespace {
using namespace ulsp::analysis;
using test::extract;

TEST(FileFacts, TemplatePackKindsIgnoreCommentsAndNestedSyntax) {
    const auto f = extract("cpp", "template<int /*...*/ N, class T> struct Box {};\n"
                                  "template<class... T> struct Types {};\n"
                                  "template<int... N> struct Values {};\n"
                                  "template<template<class...> class M> struct Meta {};\n");
    ASSERT_EQ(f.cpp->template_kinds.size(), 4U);
    EXPECT_EQ(f.str(f.cpp->template_kinds[0]), "vt");
    EXPECT_EQ(f.str(f.cpp->template_kinds[1]), "T");
    EXPECT_EQ(f.str(f.cpp->template_kinds[2]), "V");
    EXPECT_EQ(f.str(f.cpp->template_kinds[3]), "m");
}

TEST(FileFacts, TemplateArgumentsKeepTheirLiterals) {
    const auto f = test::extract("cpp", "template <> struct Tag<sizeof(\"a  b\")> {};\n"
                                        "template <> struct Tag<sizeof(\"a b\")> {};\n"
                                        "template <> struct Tag<1'000,\n    '\"',   ' '> {};\n");
    std::vector<std::string> names;
    for (const auto name : f.defs.qualified_name) {
        names.emplace_back(f.str(name));
    }
    EXPECT_EQ(names, (std::vector<std::string>{"Tag<sizeof(\"a  b\")>", "Tag<sizeof(\"a b\")>",
                                               "Tag<1'000, '\"', ' '>"}));
}

TEST(FileFacts, CppTemplateDefaultTypes) {
    const auto f =
        extract("cpp", "template<template<class> class M = app::T, int N = 1, class B = app::X, "
                       "class C = lib::Vec<app::Y>> struct Box {};\n");
    ASSERT_EQ(f.cpp->template_default_owner, (std::vector<std::uint32_t>{0, 0, 0}));
    ASSERT_EQ(f.cpp->template_default_parameter, (std::vector<std::uint32_t>{0, 2, 3}));
    ASSERT_EQ(f.cpp->template_default_type.size(), 3U);
    EXPECT_EQ(f.str(f.cpp->template_default_type[0]), "app::T");
    EXPECT_EQ(f.str(f.cpp->template_default_type[1]), "app::X");
    EXPECT_EQ(f.str(f.cpp->template_default_type[2]), "lib::Vec<app::Y>");
}

TEST(FileFacts, CppTemplateParameterNames) {
    const auto f =
        extract("cpp", "template<class T, class = T, int N = 1, "
                       "template<class> class M = T, typename... Args> struct Box {};\n");
    EXPECT_EQ(f.cpp->template_parameter_owner, (std::vector<std::uint32_t>{0, 0, 0, 0}));
    EXPECT_EQ(f.cpp->template_parameter_index, (std::vector<std::uint32_t>{0, 2, 3, 4}));
    ASSERT_EQ(f.cpp->template_parameter_name.size(), 4U);
    EXPECT_EQ(f.str(f.cpp->template_parameter_name[0]), "T");
    EXPECT_EQ(f.str(f.cpp->template_parameter_name[1]), "N");
    EXPECT_EQ(f.str(f.cpp->template_parameter_name[2]), "M");
    EXPECT_EQ(f.str(f.cpp->template_parameter_name[3]), "Args");
}

TEST(FileFacts, CppBindingCvQualifiers) {
    const auto f = extract("cpp", "struct X {}; void f(X a, const X& b, volatile X& c, "
                                  "const volatile X& d, const X* p, X* const q, "
                                  "volatile X* const r, X const& s, X volatile* t, "
                                  "X const volatile** u, X* const* v, X const* const* w) "
                                  "{ X e; }\n");
    ASSERT_EQ(f.bindings.cpp_cv.size(), f.bindings.size());
    const auto check = [&](std::string_view name, std::uint8_t cv) {
        bool found = false;
        for (std::size_t i = 0; i < f.bindings.size(); ++i) {
            if (f.str(f.bindings.name[i]) == name) {
                found = true;
                EXPECT_EQ(f.bindings.cpp_cv[i], cv) << name;
            }
        }
        EXPECT_TRUE(found) << name;
    };
    check("a", 0);
    check("b", 1);
    check("c", 2);
    check("d", 3);
    check("e", 0);
    check("p", 1);
    check("q", 0);
    check("r", 2);
    check("s", 1);
    check("t", 2);
    check("u", 3);
    check("v", 0);
    check("w", 1);
    EXPECT_TRUE(extract("python", "x = Store()\n").bindings.cpp_cv.empty());
}

} // namespace
