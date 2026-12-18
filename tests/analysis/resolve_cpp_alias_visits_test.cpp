#include "../../analysis/src/resolve/cpp_lookup.hpp"
#include "cpp_targets.hpp"

TEST(CppVisits, ElaboratedUnionTypeAssociatesItsNamespace) {
    const std::string source = "template<class> struct Box {};\n"
                               "namespace app { union U {};\nvoid f(Box<U>);\n}\n"
                               "void run(Box<union app::U> x) { f(x); }\n";
    const auto targets = ulsp::analysis::test::targets_in(source);
    EXPECT_EQ(
        std::ranges::count(targets, "main.cpp:3") + std::ranges::count(targets, "? main.cpp:3"), 1);
}

TEST(CppVisits, NonTypeDefaultDoesNotAssociateItsNamespace) {
    const std::string source =
        "namespace app { struct X {}; constexpr int X = 1;\nvoid f(...);\n}\n"
        "template<int = app::X> struct Box {};\nvoid f(...);\nvoid run(Box<> x) { f(x); }\n";
    const auto targets = ulsp::analysis::test::targets_in(source);
    EXPECT_EQ(std::ranges::count(targets, "? main.cpp:2"), 0);
    EXPECT_EQ(std::ranges::count(targets, "main.cpp:2"), 0);
    EXPECT_EQ(std::ranges::count(targets, "main.cpp:5"), 1);
}

TEST(CppVisits, ForwardingResultSubstitutionPreservesReferenceType) {
    using ulsp::analysis::resolve::cpp_substitute_comma_result;
    const std::vector<std::string_view> names{"T"};
    const std::vector<std::string> lvalue{"app::X&"};
    EXPECT_EQ(cpp_substitute_comma_result("Wrap<T>", names, lvalue), "Wrap<app::X&>");
    EXPECT_EQ(cpp_substitute_comma_result("Wrap<T&>", names, lvalue), "Wrap<app::X&>");
    EXPECT_EQ(cpp_substitute_comma_result("Wrap<T&&>", names, lvalue), "Wrap<app::X&>");
    EXPECT_EQ(cpp_substitute_comma_result("Wrap<T&&>", names, {"app::X"}), "Wrap<app::X&&>");
}

TEST(CppVisits, ComparisonInTemplateMemberTypePreservesAssociatedAlias) {
    const auto targets = ulsp::analysis::test::targets_in(
        "namespace app { struct X {}; }\nnamespace result { struct Y {}; void f(Y); "
        "}\ntemplate<bool, class> struct Box { using type = result::Y; };\nconstexpr int n = "
        "1;\nvoid run(Box<n < 2, app::X>::type x) { f(x); }\n");
    EXPECT_EQ(
        std::ranges::count(targets, "main.cpp:2") + std::ranges::count(targets, "? main.cpp:2"), 1);
}

#include <gtest/gtest.h>

#include <string>

namespace ulsp::analysis {
namespace {

using test::Files;
using test::targets;
using test::Targets;

TEST(CppVisits, ElaboratedEnumTemplateArgumentAssociatesItsNamespace) {
    const std::string source = "template<class> struct Box {};\n"
                               "namespace app { enum E { value };\nvoid f(Box<E>); }\n"
                               "void f(...);\n"
                               "void run(Box<enum app::E> x) { f(x); }\n";
    const auto actual = test::targets_in(source);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:3") + std::ranges::count(actual, "? main.cpp:3"),
              1);
}

TEST(CppVisits, AdlFindsFunctionIntroducedByNamespaceUsingDeclaration) {
    const std::string source = "namespace a { struct X {}; }\n"
                               "namespace b { void f(a::X); }\n"
                               "namespace a { using b::f; }\n"
                               "int f(...);\n"
                               "void run(a::X x) { f(x); }\n";
    const auto actual = test::targets_in(source);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2") + std::ranges::count(actual, "? main.cpp:2"),
              1);
}

TEST(CppVisits, UnknownTemplateFunctionTypeAssociatesParameterNamespace) {
    const std::string source = "namespace app { struct X {};\nvoid f(...); }\n"
                               "void f(...);\n"
                               "void run(std::function<void(app::X)> x) { f(x); }\n";
    const auto actual = test::targets_in(source);
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:2"), 1);
}

TEST(CppVisits, ExternalTemplateFunctionTypeIsAnUncertainAssociatedType) {
    const std::string prefix = "#include <external.hpp>\n"
                               "namespace app { struct X {};\nvoid f(...); }\n"
                               "void f(...);\n";
    const auto actual =
        test::targets_in(prefix + "void run(external::Box<void(app::X)> x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:3"), 1);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:3"), 0);
    const auto named =
        test::targets_in(prefix + "void run(external::Box<app::X(app::X)> x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(named, "? main.cpp:3"), 1);
    const auto missing = test::targets_in(
        prefix + "void run(external::Box<external::Result(app::X)> x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(missing, "? main.cpp:3"), 1);
    const auto unqualified =
        test::targets_in(prefix + "void run(external::Box<Result(app::X)> x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(unqualified, "? main.cpp:3"), 1);
    EXPECT_EQ(std::ranges::count(unqualified, "main.cpp:3"), 0);
    const auto value =
        test::targets_in(prefix + "void run(external::Box<sizeof(app::X)> x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(value, "main.cpp:3"), 0);
    EXPECT_EQ(std::ranges::count(value, "? main.cpp:3"), 0);
}

TEST(CppVisits, UnknownTemplateExpressionDoesNotAssociateOperandNamespace) {
    for (const auto* expression : {"sizeof(app::X)", "alignof(app::X)"}) {
        const std::string source = "namespace app { struct X {};\nvoid f(...); }\n"
                                   "void f(...);\n"
                                   "void run(Missing<" +
                                   std::string(expression) + "> x) { f(x); }\n";
        EXPECT_EQ(std::ranges::count(test::targets_in(source), "? main.cpp:2"), 0) << expression;
    }
}

TEST(CppVisits, AmbiguousUnknownTemplateCallIsUncertain) {
    const std::string source = "namespace app { struct X {};\nvoid f(...); }\n"
                               "void f(...);\n"
                               "void run(Missing<foo(app::X)> x) { f(x); }\n";
    const auto actual = test::targets_in(source);
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:2"), 1);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 0);
}

TEST(CppVisits, UnknownTemplateVoidCastDoesNotAssociateOperandNamespace) {
    const std::string source = "namespace app { struct X {}; constexpr int X = 1;\nvoid f(...); }\n"
                               "void f(...);\n"
                               "void run(Missing<void(app::X)> x) { f(x); }\n";
    EXPECT_EQ(std::ranges::count(test::targets_in(source), "? main.cpp:2"), 0);
}

TEST(CppVisits, DependentTemplateDefaultsAcrossDeclarationsAssociateResultNamespace) {
    const Files files{{"box.hpp", "template<class T, class U = typename T::type> struct Box;\n"},
                      {"main.cpp",
                       "namespace result { struct X {}; template<class T> void f(T); }\n"
                       "namespace app { struct Trait { using type = result::X; }; }\n"
                       "#include \"box.hpp\"\n"
                       "template<class T = app::Trait, class U> struct Box {};\n"
                       "void f(...);\n"
                       "void run(Box<> x) { f(x); }\n"}};
    const auto actual = targets(files);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1") + std::ranges::count(actual, "? main.cpp:1"),
              1);
}

TEST(CppVisits, EllipsisInTemplateParameterCommentDoesNotHideAssociatedType) {
    const std::string source = "namespace app { struct X {};\nvoid f(...); }\n"
                               "template<int /*...*/ N, class T> struct Box {};\n"
                               "void f(...);\n"
                               "void run(Box<1, app::X> x) { f(x); }\n";
    const auto actual = test::targets_in(source);
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:2") + std::ranges::count(actual, "main.cpp:2"),
              1);
}

TEST(CppVisits, CommentsBetweenTemplateAndMemberPreserveAssociatedArguments) {
    const std::string prefix =
        "namespace app { struct X {}; void f(...); }\n"
        "namespace other { struct Y {}; void f(...); }\n"
        "template<class> struct Outer { template<class> struct Inner {}; };\n"
        "void f(...);\n";
    for (const std::string comment :
         {" ", " /* comment */ ", " /* a */ /* b */ ", " // comment\n "}) {
        SCOPED_TRACE(comment);
        const auto actual = test::targets_in(prefix + "void run(Outer<app::X>" + comment +
                                             "::Inner<other::Y> x) { f(x); }\n");
        EXPECT_EQ(std::ranges::count(actual, "? main.cpp:2"), 1);
    }
}

TEST(CppVisits, DecltypeLocalTypeArgumentAssociatesItsNamespace) {
    const std::string source = "namespace app { struct X {};\nvoid f(...); }\n"
                               "template<class> struct Box {};\n"
                               "void run() { app::X value; Box<decltype(value)> x; f(x); }\n";
    const auto actual = test::targets_in(source);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2") + std::ranges::count(actual, "? main.cpp:2"),
              1);
}

TEST(CppVisits, UnknownTemplateDecltypeAssociatesValueType) {
    const std::string prefix = "namespace app { struct X {}; extern X value;\nvoid f(...); }\n"
                               "void f(...);\n";
    const auto actual =
        test::targets_in(prefix + "void run(std::vector<decltype(app::value)> x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:2"), 1);
    for (const auto* expr : {"sizeof(app::X)", "alignof(app::X)"}) {
        const auto value =
            test::targets_in(prefix + "void run(std::vector<" + expr + "> x) { f(x); }\n");
        EXPECT_EQ(std::ranges::count(value, "? main.cpp:2"), 0) << expr;
    }
}

TEST(CppVisits, DecltypeLocalBindingRespectsShadowingAndBlockScope) {
    const std::string prefix = "namespace app { struct X {};\nvoid f(...); }\n"
                               "namespace other { struct Y {};\nvoid f(...); }\n"
                               "template<class> struct Box {};\n";
    const auto check = [&](const std::string& body, const char* expected, const char* absent) {
        const auto actual = test::targets_in(prefix + "void run() { " + body + " }\n");
        EXPECT_EQ(std::ranges::count(actual, expected) +
                      std::ranges::count(actual, std::string("? ") + expected),
                  1);
        EXPECT_EQ(std::ranges::count(actual, absent) +
                      std::ranges::count(actual, std::string("? ") + absent),
                  0);
    };
    check("app::X value; { other::Y value; Box<decltype(value)> x; f(x); }", "main.cpp:4",
          "main.cpp:2");
    check("app::X value; { other::Y value; } Box<decltype(value)> x; f(x);", "main.cpp:2",
          "main.cpp:4");
}

TEST(CppVisits, NonTypeDefaultDoesNotAssociateItsValueTypeNamespace) {
    const std::string source = "namespace app { struct X {};\nvoid f(...); }\n"
                               "template<auto = app::X{}> struct Box {};\n"
                               "void f(...);\nvoid run(Box<> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"main.cpp:3", "main.cpp:4"}));
}

TEST(CppVisits, StandardTemplateValueArgumentDoesNotAssociateItsNamespace) {
    const std::string source =
        "namespace std { template<class T, T v> struct integral_constant {}; }\n"
        "namespace app { struct X {}; constexpr int X = 1;\nvoid f(...); }\n"
        "void f(...);\n"
        "void run(std::integral_constant<int, app::X> x) { f(x); }\n";
    const auto actual = test::targets_in(source);
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:3"), 0);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:3"), 0);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:4"), 1);
}

TEST(CppVisits, DecltypeCommaDeducesTemplateReturnFromOperand) {
    const std::string source = "namespace app { struct X {}; extern X value; void f(...); }\n"
                               "namespace other { struct Y {}; extern Y value; void f(...); }\n"
                               "template<class T> T operator,(T, other::Y);\n"
                               "template<class> struct Box {}; void f(...);\n"
                               "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:1", "? main.cpp:4", "main.cpp:4"}));
}

TEST(CppVisits, DecltypeCommaDeducesMultipleTemplateParameters) {
    for (const auto* declaration : {"template<class T, class U> T operator,(T, U);",
                                    "template<class T, class U> U operator,(U, T);"}) {
        const std::string source =
            "namespace app { struct X {}; extern X value; void f(...); }\n"
            "namespace other { struct Y {}; extern Y value; void f(...); }\n" +
            std::string(declaration) +
            "\ntemplate<class> struct Box {}; void f(...);\n"
            "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
        EXPECT_EQ(test::targets_in(source),
                  (Targets{"? main.cpp:1", "? main.cpp:4", "main.cpp:4"}));
    }
}

TEST(CppVisits, DecltypeCommaDeducesConstReferenceAndSubstitutesReturn) {
    for (const auto* declaration : {"template<class T> T operator,(const T&, other::Y);",
                                    "template<class T> T operator,(T&, other::Y);",
                                    "template<class T> T operator,(T const&, other::Y);",
                                    "template<class T> T operator,(const T, other::Y);",
                                    "template<class T> T operator,(T, const other::Y&);",
                                    "template<class T> const T& operator,(const T&, other::Y);"}) {
        const std::string source =
            "namespace app { struct X {}; extern X value; void f(...); }\n"
            "namespace other { struct Y {}; extern Y value; void f(...); }\n" +
            std::string(declaration) +
            "\ntemplate<class> struct Box {}; void f(...);\n"
            "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
        EXPECT_EQ(test::targets_in(source),
                  (Targets{"? main.cpp:1", "? main.cpp:4", "main.cpp:4"}));
    }
}

TEST(CppVisits, DecltypeCommaTemplateConcreteReturnAndOverloadUncertainty) {
    const auto source = [](const std::string& declaration) {
        return "namespace app { struct X {}; extern X value; void f(...); }\n"
               "namespace other { struct Y {}; extern Y value; void f(...); }\n" +
               declaration +
               "\ntemplate<class> struct Box {}; void f(...);\n"
               "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    };
    EXPECT_EQ(test::targets_in(source("template<class T> app::X operator,(T, other::Y);")),
              (Targets{"? main.cpp:1", "? main.cpp:4", "main.cpp:4"}));
    EXPECT_EQ(test::targets_in(source("template<class T> other::Y operator,(T, other::Y);")),
              (Targets{"? main.cpp:2", "? main.cpp:4", "main.cpp:4"}));
    EXPECT_EQ(test::targets_in(source("template<class T> T operator,(T, other::Y); "
                                      "other::Y operator,(app::X&&, other::Y);")),
              (Targets{"main.cpp:4"}));
    EXPECT_EQ(test::targets_in(source("app::X operator,(app::X, other::Y); "
                                      "template<class T, class U> U operator,(T, other::Y);")),
              (Targets{"? main.cpp:1", "? main.cpp:4", "main.cpp:4"}));
}

TEST(CppVisits, DecltypeCommaDependentCompositeReturnIsSubstituted) {
    const std::string source = "namespace app { struct X {}; extern X value; void f(...); }\n"
                               "namespace other { struct Y {}; extern Y value; void f(...); }\n"
                               "template<class T> struct Wrapper {};\n"
                               "template<class T> Wrapper<T> operator,(T, other::Y);\n"
                               "template<class> struct Box {}; void f(...);\n"
                               "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:1", "? main.cpp:5", "main.cpp:5"}));
}

TEST(CppVisits, DecltypeCommaNestedCompositeReturnIsSubstituted) {
    const std::string source =
        "namespace app { struct X {}; extern X value; void f(...); }\n"
        "namespace other { struct Y {}; extern Y value; void f(...); }\n"
        "template<class, class> struct Pair {}; template<class> struct Wrap {};\n"
        "template<class T, class U> Wrap<Pair<T,U>> operator,(T, U);\n"
        "template<class> struct Box {}; void f(...);\n"
        "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source),
              (Targets{"? main.cpp:1", "? main.cpp:2", "? main.cpp:5", "main.cpp:5"}));
}

TEST(CppVisits, DecltypeCommaForwardingReferencePreservesLvalueType) {
    const std::string source = "namespace app { struct X {}; extern X value; void f(...); }\n"
                               "namespace other { struct Y {}; extern Y value; void f(...); }\n"
                               "template<class> struct Wrap {};\n"
                               "template<class T> Wrap<T> operator,(T&&, other::Y);\n"
                               "template<class> struct Box {}; void f(...);\n"
                               "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:1", "? main.cpp:5", "main.cpp:5"}));
}

TEST(CppVisits, DecltypeCommaForwardingReferencePreservesConstLvalueType) {
    const std::string source = "namespace app { struct X {}; extern const X value; void f(...); }\n"
                               "namespace other { struct Y {}; extern Y value; void f(...); }\n"
                               "template<class> struct Wrap {};\n"
                               "template<class T> Wrap<T> operator,(T&&, other::Y);\n"
                               "template<class> struct Box {}; void f(...);\n"
                               "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:1", "? main.cpp:5", "main.cpp:5"}));
}

TEST(CppVisits, DecltypeCommaReturnTemplateUsesDeclarationScope) {
    const std::string source =
        "namespace app { struct X {}; extern X value; void f(...); }\n"
        "namespace other { struct Y {}; extern Y value; }\n"
        "namespace declaration { template<class> struct Wrap {}; "
        "template<class T> Wrap<T> operator,(T, other::Y); void f(...); }\n"
        "using declaration::operator,; template<class> struct Box {}; void f(...);\n"
        "namespace caller { template<class> struct Wrap {}; void f(...);\n"
        "void run(Box<decltype((app::value, other::value))> x) { f(x); } }\n";
    EXPECT_EQ(
        test::targets_in(source, "main.cpp:caller::run"),
        (Targets{"? main.cpp:1", "? main.cpp:3", "? main.cpp:4", "? main.cpp:5", "main.cpp:4"}));
}

TEST(CppVisits, DecltypeCommaNonTemplateReturnUsesDeclarationScope) {
    const std::string source =
        "namespace app { struct X {}; extern X value; }\n"
        "namespace other { struct Y {}; extern Y value; }\n"
        "namespace declaration { struct Result {}; Result operator,(app::X, other::Y); void "
        "f(...); }\n"
        "using declaration::operator,; template<class> struct Box {}; void f(...);\n"
        "namespace caller { struct Result {}; void f(...);\n"
        "void run(Box<decltype((app::value, other::value))> x) { f(x); } }\n";
    EXPECT_EQ(test::targets_in(source, "main.cpp:caller::run"),
              (Targets{"? main.cpp:3", "? main.cpp:4", "? main.cpp:5", "main.cpp:4"}));
}

TEST(CppVisits, DecltypeCommaMemberReturnUsesDeclarationScope) {
    const std::string source =
        "namespace other { struct Y {}; extern Y value; }\n"
        "namespace app { struct Result {}; struct X { Result operator,(other::Y); }; extern X "
        "value; void f(...); }\n"
        "template<class> struct Box {}; void f(...);\n"
        "namespace caller { struct Result {}; void f(...);\n"
        "void run(Box<decltype((app::value, other::value))> x) { f(x); } }\n";
    EXPECT_EQ(test::targets_in(source, "main.cpp:caller::run"),
              (Targets{"? main.cpp:2", "? main.cpp:3", "? main.cpp:4", "main.cpp:3"}));
}

TEST(CppVisits, DecltypeCommaSubstitutesReferenceInsideReturnTemplate) {
    const std::string source = "namespace app { struct X {}; extern X value; void f(...); }\n"
                               "namespace other { struct Y {}; extern Y value; }\n"
                               "template<class> struct Wrap {};\n"
                               "template<class T> Wrap<T&> operator,(T&&, other::Y);\n"
                               "template<class> struct Box {}; void f(...);\n"
                               "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"? main.cpp:1", "? main.cpp:5", "main.cpp:5"}));
}

TEST(CppVisits, DecltypeCommaDoesNotSubstituteQualifiedTemplateNames) {
    const std::string source = "namespace app { struct X {}; extern X value; void f(...); }\n"
                               "namespace other { struct Y {}; extern Y value; void f(...); }\n"
                               "namespace tag { struct T {}; void f(...); }\n"
                               "template<class...> struct Wrap {};\n"
                               "template<class T> Wrap<Wrap<T>, tag::T> operator,(T, other::Y);\n"
                               "template<class> struct Box {}; void f(...);\n"
                               "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
    EXPECT_EQ(test::targets_in(source), (Targets{"main.cpp:6"}));
}

TEST(CppVisits, DecltypeCommaUnknownOrAmbiguousTemplateDoesNotUseBuiltin) {
    for (const auto* declaration :
         {"template<class T, class U> T operator,(T, other::Y);",
          "template<class T> T operator,(T, other::Y); template<class U> U operator,(app::X, U);",
          "template<class T> T operator,(T, T);", "template<class T> T operator,(T*, other::Y);",
          "template<class T> T operator,(T&&, T);",
          "template<class T> T operator,(T, other::Y); app::X operator,(app::X, other::Y);",
          "template<class T> T operator,(T&&, other::Y); other::Y operator,(app::X&, other::Y);",
          "template<class T> T operator,(const T&, other::Y); other::Y operator,(app::X&, "
          "other::Y);",
          "template<class T> T operator,(T, other::Y); other::Y operator,(const app::X&, "
          "other::Y);",
          "template<class T> T operator,(const T&, other::Y); template<class U> U operator,(U&, "
          "other::Y);",
          "template<class T> requires false T operator,(T, other::Y);"}) {
        const std::string source =
            "namespace app { struct X {}; extern X value; void f(...); }\n"
            "namespace other { struct Y {}; extern Y value; void f(...); }\n" +
            std::string(declaration) +
            "\ntemplate<class> struct Box {}; void f(...);\n"
            "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n";
        EXPECT_EQ(test::targets_in(source), (Targets{"main.cpp:4"}));
    }
}

TEST(CppVisits, AHeaderInARepeatedHeaderIsReadAgain) {
    const Files files{{"decl.hpp", "using a::f;\n"},
                      {"wrap.hpp", "#include \"decl.hpp\"\n"},
                      {"main.cpp", "namespace a {\nvoid f() {}\n}\n#include \"wrap.hpp\"\n"
                                   "namespace a {\nvoid f(int) {}\n}\n#include \"wrap.hpp\"\n"
                                   "void run() { f(1); }\n"}};
    EXPECT_EQ(targets(files), Targets{"main.cpp:6"});
}

TEST(CppVisits, CommaAliasFromRepeatedHeader) {
    const Files files{{"h.hpp", "#if FIRST\nusing Arg=app::X;\n#else\nusing "
                                "Arg=other::Y;\n#endif\nresult::Z operator,(Arg&,other::Y); int "
                                "operator,(int,other::Y);\n"},
                      {"main.cpp",
                       "namespace app { struct X {}; extern X value; }\n"
                       "namespace other { struct Y {}; extern Y value; }\n"
                       "namespace result { struct Z {}; void f(...); }\n"
                       "#define FIRST 1\n#include \"h.hpp\"\n#undef FIRST\n#include \"h.hpp\"\n"
                       "template<class> struct Box {}; void f(...);\n"
                       "void run(Box<decltype((app::value, other::value))> x) { f(x); }\n"}};
    EXPECT_EQ(targets(files, "main.cpp:run"), (Targets{"main.cpp:8"}));
}

TEST(CppVisits, AnIncludeUnderAnIfIsADoubtUntilTheNextOne) {
    for (const std::string guard : {"#pragma once\n", "// read each time\n"}) {
        SCOPED_TRACE(guard);
        const std::string branch = "#if A\n#include \"f.hpp\"\n#endif\n";
        const std::string plain = "#include \"f.hpp\"\n";
        const std::string run = "void run() { f(); }\n";
        const auto at = [&](const std::string& main) {
            return targets(Files{{"f.hpp", guard + "void f();\n"}, {"main.cpp", main}});
        };
        EXPECT_EQ(at(branch + run + plain), Targets{"? f.hpp:2"});
        EXPECT_EQ(at(branch + plain + run), Targets{"f.hpp:2"});
        EXPECT_EQ(at(plain + run + branch), Targets{"f.hpp:2"});
    }
}

TEST(CppVisits, ADirectiveIsAsSureAsItsIncludeWas) {
    const std::string lib = "namespace lib {\nvoid f();\n}\n";
    const std::string branch = "#if A\n#include \"use.hpp\"\n#endif\n";
    const std::string plain = "#include \"use.hpp\"\n";
    const std::string run = "void run() { f(); }\n";
    const auto at = [&](const std::string& main) {
        return targets(
            Files{{"use.hpp", "#pragma once\nusing namespace lib;\n"}, {"main.cpp", lib + main}});
    };
    EXPECT_EQ(at(branch + run + plain), Targets{"? main.cpp:2"});
    EXPECT_EQ(at(branch + plain + run), Targets{"main.cpp:2"});
}

TEST(CppVisits, AStatementReadAgainMayNameAnotherNamespace) {
    const std::string first = "namespace a {\nvoid f();\n}\n";
    const std::string second = "namespace b { namespace a {\nvoid f(int);\n} }\n";
    const std::string include = "#include \"use.hpp\"\n";
    const std::string calls = "namespace b { void run() { f(); f(1); } }\n";
    const auto with = [&](const std::string& statement) {
        return targets(Files{{"use.hpp", "namespace b { " + statement + " }\n"},
                             {"main.cpp", first + include + second + include + calls}},
                       "main.cpp:b::run");
    };
    EXPECT_EQ(with("using a::f;"), (Targets{"main.cpp:2", "main.cpp:6"}));
    // What `b::a` holds shows in `b` itself, and hides what `::a` shows outside.
    EXPECT_EQ(with("using namespace a;"), (Targets{"? main.cpp:6", "main.cpp:6"}));
}

TEST(CppVisits, WhatAHeaderReadLaterIncludesIsReadToo) {
    const auto at = [](const std::string& main) {
        return targets(Files{{"child.hpp", "#pragma once\nvoid f();\n"},
                             {"wrap.hpp", "#pragma once\n#include \"child.hpp\"\n"},
                             {"main.cpp", main}});
    };
    const std::string branch = "#if A\n#include \"wrap.hpp\"\n#endif\n";
    const std::string plain = "#include \"wrap.hpp\"\n";
    const std::string run = "void run() { f(); }\n";
    EXPECT_EQ(at(branch + plain + run), Targets{"child.hpp:2"});
    EXPECT_EQ(at(branch + run + plain), Targets{"? child.hpp:2"});
}

} // namespace
} // namespace ulsp::analysis
