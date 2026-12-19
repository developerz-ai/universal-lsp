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
    for (std::size_t i = 0; i < f.bindings.size(); ++i) {
        const auto name = f.str(f.bindings.name[i]);
        if (name == "t") {
            EXPECT_EQ(f.str(f.bindings.type[i]), "X*");
        }
        if (name == "u" || name == "v" || name == "w") {
            EXPECT_EQ(f.str(f.bindings.type[i]), "X**");
        }
    }
    EXPECT_TRUE(extract("python", "x = Store()\n").bindings.cpp_cv.empty());
}

TEST(FileFacts, ConstrainedLambdaDoesNotConstrainEnclosingTemplate) {
    const auto f = extract("cpp", "template<class T> void f(T x) { "
                                  "auto l = []<class U>(U y) requires true { return y; }; }\n"
                                  "template<class T> void g(T x) requires true {}\n");
    const auto& arity = f.cpp->arity;
    bool found_f = false, found_g = false;
    for (std::size_t i = 0; i < arity.function.size(); ++i) {
        const auto name = f.str(f.defs.name[arity.function[i]]);
        if (name == "f") {
            found_f = true;
            EXPECT_NE(arity.shape[i] & ulsp::analysis::extract::cpp_shape::simple_template, 0);
        }
        if (name == "g") {
            found_g = true;
            EXPECT_EQ(arity.shape[i] & ulsp::analysis::extract::cpp_shape::simple_template, 0);
        }
    }
    EXPECT_TRUE(found_f);
    EXPECT_TRUE(found_g);
}

TEST(FileFacts, ParameterCommentRawStringMarkerDoesNotHideDirective) {
    const auto f = extract("cpp", "void f(int a /* R\"( */\n#if FEATURE\n, int b\n#endif\n);\n");
    const auto& arity = f.cpp->arity;
    ASSERT_EQ(arity.function.size(), 1U);
    EXPECT_EQ(arity.least[0], 1);
    EXPECT_EQ(arity.most[0], ulsp::analysis::extract::kAnyArity);
}

TEST(FileFacts, NestedClassTemplatesKeepFunctionTemplateShapes) {
    const auto f = extract("cpp", "template<class T> struct Outer {\n"
                                  "  template<class U> struct Inner {\n"
                                  "    template<class V> void simple(V);\n"
                                  "    template<class V> void constrained(V) requires true;\n"
                                  "  };\n"
                                  "};\n");
    const auto& arity = f.cpp->arity;
    bool simple = false, constrained = false;
    for (std::size_t i = 0; i < arity.function.size(); ++i) {
        const auto name = f.str(f.defs.name[arity.function[i]]);
        if (name == "simple") {
            simple = true;
            EXPECT_NE(arity.shape[i] & ulsp::analysis::extract::cpp_shape::simple_template, 0);
        } else if (name == "constrained") {
            constrained = true;
            EXPECT_EQ(arity.shape[i] & ulsp::analysis::extract::cpp_shape::simple_template, 0);
        }
    }
    EXPECT_TRUE(simple);
    EXPECT_TRUE(constrained);
}

} // namespace
