#include "../../analysis/src/resolve/cpp_paths.hpp"
#include "cpp_targets.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;
using test::Files;
using test::targets;
using test::Targets;

TEST(CppVisits, ComparisonInTemplatePathKeepsMember) {
    EXPECT_EQ(resolve::cpp_untemplated("Box<n < 2, app::X>::type"), "Box::type");
}

TEST(CppVisits, InvalidTemplateArgumentsDoNotProduceSpeculativeArguments) {
    for (const std::string_view text :
         {"Box<n < 2, app::X>", "Box<n < 2, app::X", "Box<trait<int>::value, app::X, @>"}) {
        SCOPED_TRACE(text);
        std::size_t calls = 0;
        const auto visit = [&](std::size_t, std::string_view) { return ++calls, true; };
        const auto end = resolve::cpp_template_arguments(text, text.find('<'), visit);
        const bool valid = text == "Box<n < 2, app::X>";
        EXPECT_EQ(end == std::string_view::npos, !valid);
        EXPECT_EQ(calls, valid ? 2U : 0U);
    }
}

TEST(CppVisits, MemberPointerRecoveryIsLimitedToFunctionTypes) {
    for (const auto* text : {"Box<void (app::X::*)()>", "Box<int (app::X::*)(int) const, app::Y>",
                             "Box<void (app::X::*)(), void (other::*)()>"}) {
        SCOPED_TRACE(text);
        std::size_t calls = 0;
        const auto visit = [&](std::size_t, std::string_view) { return ++calls, true; };
        EXPECT_NE(resolve::cpp_template_arguments(text, std::string_view(text).find('<'), visit),
                  std::string_view::npos);
        EXPECT_GT(calls, 0);
    }
    for (const auto* text : {"Box<app::*>", "Box<void (app::*)>", "Box<void (app::X::*)(), @>",
                             "Box<void (app::*)(decltype(other::Y::*))>",
                             "Box<void (app::X::*)(), decltype(other::Y::*)>"}) {
        SCOPED_TRACE(text);
        std::size_t calls = 0;
        const auto visit = [&](std::size_t, std::string_view) { return ++calls, true; };
        EXPECT_EQ(resolve::cpp_template_arguments(text, std::string_view(text).find('<'), visit),
                  std::string_view::npos);
        EXPECT_EQ(calls, 0);
    }
}

TEST(CppVisits, TemplateValueTokensDoNotHideAssociatedTypes) {
    const std::string prefix = "namespace app { struct X {};\nvoid f(...);\n}\n"
                               "template<auto, class> struct Box {};\nvoid f(...);\n";
    for (const auto* value : {"'>'", "','", "'<'", "'\\\''", "1 /* >, < */", "\">,<\"",
                              "\"\\\">,<\"", "R\"tag(>,<\")tag\"", "0xA'B", "1 < 2"}) {
        SCOPED_TRACE(value);
        EXPECT_EQ(test::targets_in(prefix + "void run(Box<" + value + ", app::X> x) { f(x); }\n"),
                  (Targets{"? main.cpp:2", "? main.cpp:5", "main.cpp:1", "main.cpp:4"}));
    }
}

TEST(CppVisits, ComparisonWithNamedValueDoesNotHideAssociatedType) {
    const std::string source = "namespace app { struct X {};\nvoid f(...);\n}\n"
                               "constexpr int n = 1;\ntemplate<bool, class> struct Box {};\n"
                               "void f(...);\nvoid run(Box<n < 2, app::X> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source),
              (Targets{"? main.cpp:2", "? main.cpp:6", "main.cpp:1", "main.cpp:5"}));
}

TEST(CppVisits, NestedTemplateValueDoesNotHideAssociatedType) {
    const std::string source =
        "namespace app { struct X {};\nvoid f(...);\n}\n"
        "template<class> struct trait { static constexpr bool value = true; };\n"
        "template<bool, class> struct Box {};\nvoid f(...);\n"
        "void run(Box<trait<int>::value, app::X> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source),
              (Targets{"? main.cpp:2", "? main.cpp:6", "main.cpp:1", "main.cpp:4", "main.cpp:5"}));
}

TEST(CppVisits, BracedValueDoesNotSplitTemplateArguments) {
    const std::string source = "namespace other { struct Y { int n; };\nvoid f(...);\n}\n"
                               "namespace app { struct Z {};\nvoid f(...);\n}\n"
                               "struct S { int n; other::Y y; };\n"
                               "template<auto, class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<S{0, other::Y{1}}, app::Z> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:5", "? main.cpp:9", "main.cpp:1",
                                                 "main.cpp:4", "main.cpp:7", "main.cpp:8"}));
}

TEST(CppVisits, CommentsBeforeTypeArgumentsAreNotNames) {
    const std::string prefix = "namespace app { struct X {};\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n";
    EXPECT_EQ(test::targets_in(prefix + "void run(Box</*note*/ app::X> x) { f(x); }\n"),
              (Targets{"? main.cpp:2", "? main.cpp:5", "main.cpp:1", "main.cpp:4"}));
}

TEST(CppVisits, CommentOnlyTemplateArgumentUsesDefault) {
    const std::string prefix = "namespace app { struct X {};\nvoid f(...);\n}\n"
                               "template<class = app::X> struct Box {};\nvoid f(...);\n";
    for (const std::string comment : {"/* empty */", "/* a */ /* b */", "// empty\n"}) {
        SCOPED_TRACE(comment);
        EXPECT_EQ(test::targets_in(prefix + "void run(Box<" + comment + "> x) { f(x); }\n"),
                  (Targets{"? main.cpp:2", "? main.cpp:5", "main.cpp:4"}));
    }
}

TEST(CppVisits, NestedDefaultValueArgumentDoesNotAssociateItsType) {
    const std::string source = "namespace app { struct X {};\nvoid f(...);\n}\n"
                               "template<auto> struct Inner {};\n"
                               "template<class = Inner<app::X{}>> struct Outer {};\n"
                               "void f(...);\nvoid run(Outer<> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"main.cpp:5", "main.cpp:6"}));
}

TEST(CppVisits, FunctionTypeArgumentAssociatesParameterType) {
    const std::string source = "namespace app { struct X {};\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<void(app::X)> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source),
              (Targets{"? main.cpp:2", "? main.cpp:5", "main.cpp:1", "main.cpp:4"}));
}

TEST(CppVisits, FunctionTypeArgumentAssociatesReturnType) {
    const std::string source = "namespace app { struct X {};\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<app::X()> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source),
              (Targets{"? main.cpp:2", "? main.cpp:5", "main.cpp:1", "main.cpp:4"}));
}

TEST(CppVisits, FunctionTypeArgumentAssociatesNestedPointerParameter) {
    const std::string source = "namespace app { struct X {};\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<void(*)(void(*)(app::X))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source),
              (Targets{"? main.cpp:2", "? main.cpp:5", "main.cpp:1", "main.cpp:4"}));
}

TEST(CppVisits, FunctionTypeArgumentAssociatesAllParameterTypes) {
    const std::string source = "namespace app { struct X {};\nvoid f(...);\n}\n"
                               "namespace other { struct Y {};\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<void(app::X, other::Y)> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:2", "? main.cpp:5", "? main.cpp:8",
                                                 "main.cpp:1", "main.cpp:4", "main.cpp:7"}));
}

TEST(CppVisits, DecltypeArgumentAssociatesDeclaredValueType) {
    const std::string source = "namespace app { struct X {}; extern X value;\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<decltype(app::value)> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:2", "? main.cpp:5", "main.cpp:4"}));
}

TEST(CppVisits, DecltypeWrappedValueAssociatesDeclaredType) {
    const std::string prefix = "namespace app { struct X {}; extern X value;\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n";
    for (const auto* type : {"decltype((app::value))", "decltype(app::value) const"}) {
        SCOPED_TRACE(type);
        EXPECT_EQ(test::targets_in(prefix + "void run(Box<" + type + "> x) { f(x); }\n"),
                  (Targets{"? main.cpp:2", "? main.cpp:5", "main.cpp:4"}));
    }
}

TEST(CppVisits, DecltypeExpressionsDoNotAssociateOperandTypes) {
    const std::string prefix = "namespace app { struct X {}; extern X value;\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n";
    for (const auto* type :
         {"decltype((app::value, 1))", "decltype(&app::value == nullptr)",
          "decltype((app::value), (app::value, 1))", "decltype(sizeof(app::value))",
          "decltype(app::value, 42) const", "decltype(true ? 1 : sizeof(app::value))",
          "decltype(static_cast<void>(app::value))", "decltype(noexcept(app::value))",
          "decltype((app::value, 0) + 1)"}) {
        SCOPED_TRACE(type);
        EXPECT_EQ(test::targets_in(prefix + "void run(Box<" + type + "> x) { f(x); }\n"),
                  (Targets{"main.cpp:4", "main.cpp:5"}));
    }
}

TEST(CppVisits, DecltypeCommaAssociatesResultNotDiscardedOperand) {
    const std::string source =
        "namespace app { struct X {}; extern X value;\nvoid f(...);\n}\n"
        "namespace other { struct Y {}; extern Y value;\nvoid f(...);\n}\n"
        "template<class> struct Box {};\nvoid f(...);\n"
        "void run(Box<decltype((static_cast<void>(app::value), other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:5", "? main.cpp:8", "main.cpp:7"}));
}

TEST(CppVisits, DecltypeParenthesizedVoidCommaAssociatesResult) {
    const std::string prefix = "namespace app { struct X {}; extern X value;\nvoid f(...);\n}\n"
                               "namespace other { struct Y {}; extern Y value;\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n";
    for (const auto* expr :
         {"((static_cast<void>(app::value)), other::value)",
          "(((static_cast<void>(app::value))), other::value)",
          "(static_cast<void>((app::value)), other::value)",
          "((static_cast< void >(app::value)), other::value)",
          "((static_cast</* before */ void /* after */>(app::value)), other::value)",
          "((static_cast<void>(8 / 2)), other::value)",
          "((static_cast<void>(8 /* ) , */ / 2)), other::value)",
          "((static_cast<void>(\"),\"[0])), other::value)"}) {
        SCOPED_TRACE(expr);
        EXPECT_EQ(test::targets_in(prefix + "void run(Box<decltype(" + expr + ")> x) { f(x); }\n"),
                  (Targets{"? main.cpp:5", "? main.cpp:8", "main.cpp:7"}));
    }
}

TEST(CppVisits, DecltypeOverloadedCommaDoesNotAssociateRightOperand) {
    const std::string p = "namespace app { struct X {}; extern X value;\nvoid f(...);\n}\n"
                          "namespace other { struct Y {}; extern Y value;\nvoid f(...);\n}\n"
                          "int operator,(app::X, other::Y);\n"
                          "template<class> struct Box {};\nvoid f(...);\n";
    for (const auto* expr : {"app::value, other::value", "(app::value), (other::value)"})
        EXPECT_EQ(test::targets_in(p + "void run(Box<decltype((" + expr + "))> x){f(x);}\n"),
                  (Targets{"main.cpp:8", "main.cpp:9"}));
}

TEST(CppVisits, DecltypeCommaUsesOverloadResultType) {
    const std::string source = "namespace app { struct X { operator int(); }; extern X value; "
                               "using Base=X; using Arg=Base; }\n"
                               "namespace other { struct Y {}; extern Y value; }\n"
                               "namespace result { struct Z {};\nvoid f(...);\n}\n"
                               "using Arg=other::Y; namespace app { result::Z operator,(Arg&, "
                               "other::Y); } int operator,(int, other::Y);\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:4", "? main.cpp:8", "main.cpp:7"}));
}

TEST(CppVisits, DecltypeMemberCommaUsesOverloadResultType) {
    const std::string source =
        "namespace other { struct Y {}; extern Y value; }\n"
        "namespace result { struct Z {};\nvoid f(...);\n}\n"
        "namespace app { struct X { result::Z operator,(other::Y) const &; }; extern X value; }\n"
        "template<class> struct Box {};\nvoid f(...);\n"
        "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:3", "? main.cpp:7", "main.cpp:6"}));
}

TEST(CppVisits, DecltypeClassCommaWithoutOverloadUsesRightType) {
    const std::string source = "namespace app { struct X {}; extern X value; }\n"
                               "namespace other { struct Y {}; extern Y value;\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:3", "? main.cpp:6", "main.cpp:5"}));
}

TEST(CppVisits, DecltypeAmbiguousCommaDoesNotChooseResult) {
    const std::string source = "namespace app { struct X {}; extern X value; }\n"
                               "namespace other { struct Y {}; extern Y value; }\n"
                               "namespace result { struct Z {};\nvoid f(...);\n}\n"
                               "result::Z operator,(app::X, other::Y);\n"
                               "int operator,(app::X&, other::Y);\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"main.cpp:8", "main.cpp:9"}));
}

TEST(CppVisits, DecltypeCommaWithUnknownConversionDoesNotChooseResult) {
    const std::string source = "namespace app { struct X {}; extern X value; }\n"
                               "namespace other { struct Y {}; extern Y value; }\n"
                               "namespace result { struct Z {};\nvoid f(...);\n}\n"
                               "struct Convert { Convert(app::X); };\n"
                               "result::Z operator,(app::X, other::Y);\n"
                               "int operator,(Convert, other::Y);\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"main.cpp:10", "main.cpp:9"}));
}

TEST(CppVisits, DecltypeCommaDoesNotSelectUndeducibleFunctionTemplate) {
    const std::string source = "namespace app { struct X {}; extern X value; }\n"
                               "namespace other { struct Y {}; extern Y value;\nvoid f(...);\n}\n"
                               "namespace result { struct Z {};\nvoid f(...);\n}\n"
                               "template<class T> result::Z operator,(app::X, other::Y);\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"main.cpp:10", "main.cpp:9"}));
}

TEST(CppVisits, DecltypeCommaTemplateDeductionRemainsConservative) {
    for (const auto* parameter : {"class T", "class T = int"}) {
        const std::string source =
            "namespace app { struct X {}; extern X value; }\n"
            "namespace other { struct Y {}; extern Y value; void f(...); }\n"
            "namespace result { struct Z {}; void f(...); }\n" +
            std::string("template<") + parameter +
            "> result::Z operator,(app::X, other::Y);\n"
            "template<class> struct Box {};\nvoid f(...);\n"
            "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
        const auto actual = test::targets_in(source);
        EXPECT_EQ(std::ranges::find(actual, "? main.cpp:3"), actual.end());
        EXPECT_EQ(std::ranges::find(actual, "main.cpp:3"), actual.end());
    }
}

TEST(CppVisits, DecltypeCommaUndeducibleTemplateDoesNotHideConcreteOverload) {
    const std::string source = "namespace app { struct X {}; extern X value; }\n"
                               "namespace other { struct Y {}; extern Y value; void f(...); }\n"
                               "namespace result { struct Z {};\nvoid f(...);\n}\n"
                               "template<class T> int operator,(app::X, other::Y);\n"
                               "result::Z operator,(app::X, other::Y);\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:4", "? main.cpp:9", "main.cpp:8"}));
}

TEST(CppVisits, DecltypeCommaDeducibleTemplateDoesNotHideCompetingOverload) {
    const std::string source = "namespace app { struct X {}; extern X value; }\n"
                               "namespace other { struct Y {}; extern Y value; }\n"
                               "namespace result { struct Z {};\nvoid f(...);\n}\n"
                               "template<class T> int operator,(T, other::Y);\n"
                               "result::Z operator,(app::X, other::Y);\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"main.cpp:8", "main.cpp:9"}));
}

TEST(CppVisits, DecltypeCommaDoesNotAssociateUnrelatedOperatorResult) {
    for (const auto* parameter : {"int, app::X", "app::X, int"}) {
        const std::string source =
            "namespace app { struct X {}; extern X value; }\n"
            "namespace other { struct Y {}; extern Y value; }\n"
            "namespace result { struct Z {};\nvoid f(...);\n}\n"
            "result::Z operator,(" +
            std::string(parameter) +
            ");\n"
            "template<class> struct Box {};\nvoid f(...);\n"
            "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
        EXPECT_EQ(test::targets_in(source), (Targets{"main.cpp:7", "main.cpp:8"}));
    }
}

TEST(CppVisits, DecltypeBuiltinCommaWithIntegerAndClassPointer) {
    const std::string source = "namespace app { struct X {}; extern X* value;\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<decltype((1, app::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:2", "? main.cpp:5", "main.cpp:4"}));
}

TEST(CppVisits, DecltypeIntegerAndClassMayOverloadComma) {
    const std::string source = "namespace app { struct X {}; extern X value;\nvoid f(...);\n}\n"
                               "int operator,(int, app::X);\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<decltype((1, app::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"main.cpp:5", "main.cpp:6"}));
}

TEST(CppVisits, DecltypeBuiltinCommaWithBooleanAndClassPointer) {
    const std::string source = "namespace app { struct X {}; extern X* value;\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<decltype((true, app::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:2", "? main.cpp:5", "main.cpp:4"}));
}

TEST(CppVisits, DecltypeBooleanAndClassMayOverloadComma) {
    const std::string source = "namespace app { struct X {}; extern X value;\nvoid f(...);\n}\n"
                               "int operator,(bool, app::X);\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<decltype((true, app::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"main.cpp:5", "main.cpp:6"}));
}

TEST(CppVisits, DecltypePointerOperandsUseBuiltinComma) {
    const std::string source = "namespace app { struct X {}; extern X* value;\nvoid f(...);\n}\n"
                               "namespace other { struct Y {}; extern Y* value;\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:5", "? main.cpp:8", "main.cpp:7"}));
}

TEST(CppVisits, DecltypeScalarVariableAndPointerUseBuiltinComma) {
    const std::string source = "namespace app { extern int value; }\n"
                               "namespace other { struct Y {}; extern Y* value;\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:3", "? main.cpp:6", "main.cpp:5"}));
}

TEST(CppVisits, DecltypePointerAndClassMayOverloadComma) {
    const std::string source = "namespace app { struct X {}; extern X* value;\nvoid f(...);\n}\n"
                               "namespace other { struct Y {}; extern Y value;\nvoid f(...);\n}\n"
                               "int operator,(app::X*, other::Y);\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"main.cpp:8", "main.cpp:9"}));
}

TEST(CppVisits, FunctionTypeAssociatesDecltypeAndOtherParameter) {
    const std::string source = "namespace app { struct X {}; extern X value;\nvoid f(...);\n}\n"
                               "namespace other { struct Y {};\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<void(decltype(app::value), other::Y)> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:2", "? main.cpp:5", "? main.cpp:8",
                                                 "main.cpp:4", "main.cpp:7"}));
}

TEST(CppVisits, DecltypeUnqualifiedValueUsesLexicalScope) {
    const std::string source = "namespace app { struct X {};\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "extern app::X value;\n"
                               "void run(Box<decltype(value)> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:2", "? main.cpp:5", "main.cpp:4"}));
}

TEST(CppVisits, DecltypeUnqualifiedValueFindsEnclosingNamespace) {
    const std::string source = "namespace app { struct X {};\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "namespace outer { extern app::X value; namespace inner {\n"
                               "void run(Box<decltype(value)> x) { f(x); }\n}}\n";
    EXPECT_EQ(test::targets_in(source, "main.cpp:outer::inner::run"),
              (Targets{"? main.cpp:2", "? main.cpp:5", "main.cpp:4"}));
}

TEST(CppVisits, DecltypeUnqualifiedValueHonorsShadowing) {
    const std::string source = "namespace app { struct X {};\nvoid f(...);\n}\n"
                               "namespace other { struct Y {};\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "extern app::X value; namespace inner { extern other::Y value;\n"
                               "void run(Box<decltype(value)> x) { f(x); }\n}\n";
    EXPECT_EQ(test::targets_in(source, "main.cpp:inner::run"),
              (Targets{"? main.cpp:5", "? main.cpp:8", "main.cpp:7"}));
}

TEST(CppVisits, MemberFunctionPointerAssociatesOwner) {
    const std::string source = "namespace app { struct X {};\nvoid f(...);\n}\n"
                               "template<class> struct Box {};\nvoid f(...);\n"
                               "void run(Box<void (app::X::*)()> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:2", "? main.cpp:5", "main.cpp:4"}));
}

void expect_fresh(const CodeGraph& g, const Files& files) {
    CodeGraph fresh;
    test::load(fresh, files);
    EXPECT_EQ(test::reference_edges(g), test::reference_edges(fresh));
}

// outer.hpp's new includes are not resolved yet when leaf.hpp goes.
TEST(CppVisits, AHeaderRemovedAfterAnIncluderWasSavedReachesTheRoot) {
    Files files{{"leaf.hpp", "#pragma once\nusing namespace lib;\n"},
                {"middle.hpp", "#pragma once\n#include \"leaf.hpp\"\n"},
                {"outer.hpp", "#pragma once\n#include \"middle.hpp\"\n"},
                {"app.cpp", "namespace lib { void f(); }\n#include \"outer.hpp\"\n"
                            "void run() { f(); }\n"}};
    CodeGraph g;
    test::load(g, files);
    EXPECT_EQ(targets(g, "app.cpp:run"), Targets{"app.cpp:1"});
    files["outer.hpp"] += "int other;\n";
    test::feed(g, "outer.hpp", files["outer.hpp"]);
    g.remove("leaf.hpp");
    files.erase("leaf.hpp");
    g.settle();
    expect_fresh(g, files);
}

TEST(CppVisits, AStatementThatMovesToAnotherNamespaceReachesIncluders) {
    for (const std::string statement : {"using namespace a;", "using a::f;", "namespace n = a;"}) {
        SCOPED_TRACE(statement);
        const std::string call = statement.starts_with("namespace") ? "n::f" : "f";
        Files files{
            {"use.hpp", "#pragma once\nnamespace a { void f(); }\nnamespace b {\n"
                        "namespace c { " +
                            statement + " }\n}\n"},
            {"main.cpp", "#include \"use.hpp\"\nnamespace b { void run() { " + call + "(); } }\n"}};
        CodeGraph g;
        test::load(g, files);
        files["use.hpp"] = "#pragma once\nnamespace a { void f(); }\nnamespace b {\n"
                           "namespace c { } " +
                           statement + "\n}\n";
        test::feed(g, "use.hpp", files["use.hpp"]);
        g.settle();
        EXPECT_EQ(targets(g, "main.cpp:b::run"), Targets{"use.hpp:2"});
        expect_fresh(g, files);
    }
}

// What an `#if` holds is in the signature, nested or not.
TEST(CppVisits, ADefinitionThatEntersAnIfReachesIncluders) {
    const std::string head = "#pragma once\n#if A\n#if B\nint x;\n#endif\n";
    Files files{{"f.hpp", head + "#endif\nvoid f();\n"},
                {"main.cpp", "#include \"f.hpp\"\nvoid run() { f(); }\n"}};
    CodeGraph g;
    test::load(g, files);
    EXPECT_EQ(targets(g), Targets{"f.hpp:7"});
    files["f.hpp"] = head + "void f();\n#endif\n";
    test::feed(g, "f.hpp", files["f.hpp"]);
    g.settle();
    EXPECT_EQ(targets(g), Targets{"? f.hpp:6"});
    expect_fresh(g, files);
}
} // namespace
