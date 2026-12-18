#include "cpp_targets.hpp"

#include <gtest/gtest.h>

using namespace ulsp::analysis;

TEST(CppVisits, SpacedDecltypeArgumentAssociatesValueTypeNamespace) {
    const auto actual = test::targets_in("namespace app { struct X {}; X value; void f(...); }\n"
                                         "template<class T> struct Box {};\n"
                                         "void run(Box<decltype (app::value)> x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:1") + std::ranges::count(actual, "main.cpp:1"),
              1);
}

TEST(CppVisits, SpacedDecltypeWithNestedParenthesesAssociatesValueTypeNamespace) {
    const auto actual = test::targets_in("namespace app { struct X {}; X value; void f(...); }\n"
                                         "template<class T> struct Box {};\n"
                                         "void run(Box<decltype (((app::value)))> x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:1") + std::ranges::count(actual, "main.cpp:1"),
              1);
}

TEST(CppVisits, CommentBetweenDecltypeAndParenthesisAssociatesValueTypeNamespace) {
    const auto actual = test::targets_in(
        "namespace app { struct X {}; X value; void f(...); }\n"
        "template<class T> struct Box {};\n"
        "void run(Box</* comment */ decltype /* comment */ (app::value)> x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:1") + std::ranges::count(actual, "main.cpp:1"),
              1);
}

TEST(CppVisits, SpacedDecltypeWithCommentedSiblingAssociatesValueTypeNamespace) {
    const auto actual =
        test::targets_in("namespace app { struct X {}; X value; void f(...); }\n"
                         "template<class T, int N> struct Box {};\n"
                         "void run(Box<decltype (app::value), /* count */ 1> x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:1") + std::ranges::count(actual, "main.cpp:1"),
              1);
}

TEST(CppVisits, ValueArgumentDoesNotAssociateValueNamespace) {
    const auto actual = test::targets_in("namespace app { constexpr int value = 1; void f(...); }\n"
                                         "template<int N> struct Box {};\n"
                                         "void f(...);\nvoid run(Box<(app::value)> x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:1") + std::ranges::count(actual, "main.cpp:1"),
              0);
}

TEST(CppVisits, ClassValuedNonTypeDefaultDoesNotAssociateNamespace) {
    const auto actual = test::targets_in("namespace app { struct X {}; int f(...); }\n"
                                         "template<auto N = app::X{}> struct Box {};\n"
                                         "long f(...);\nvoid run(Box<> x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:1") + std::ranges::count(actual, "main.cpp:1"),
              0);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:3"), 1);
}

TEST(CppVisits, DefaultAddedAfterDefinitionAssociatesNamespace) {
    const auto actual = test::targets_in(
        "namespace app { struct X {}; void f(...); }\n"
        "template<class T> struct Box {};\ntemplate<class T = app::X> struct Box;\n"
        "void run(Box<> x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:1") + std::ranges::count(actual, "main.cpp:1"),
              1);
}

TEST(CppVisits, DefaultAddedAfterUseDoesNotAssociateNamespace) {
    // The incomplete program must not borrow a default declared after its use.
    const auto actual = test::targets_in("namespace app { struct X {}; void f(...); }\n"
                                         "template<class T> struct Box {};\nvoid f(...);\n"
                                         "void run(Box<> x) { f(x); }\n"
                                         "template<class T = app::X> struct Box;\n");
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:1") + std::ranges::count(actual, "main.cpp:1"),
              0);
}

TEST(CppVisits, OtherTemplateDefaultDoesNotAssociateNamespace) {
    const auto actual = test::targets_in("namespace app { struct X {}; void f(...); }\n"
                                         "template<class T = app::X> struct Other {};\n"
                                         "template<class T = int> struct Box {};\nvoid f(...);\n"
                                         "void run(Box<> x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:1") + std::ranges::count(actual, "main.cpp:1"),
              0);
}

TEST(CppVisits, CommentOnlyArgumentUsesDependentDefault) {
    const auto actual = test::targets_in(
        "namespace result { struct X {}; void f(...); }\n"
        "namespace holder { struct H { using type = result::X; }; }\n"
        "template<class T = holder::H, class U = typename T::type> struct Box {};\n"
        "void run(Box</* empty */> x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:1") + std::ranges::count(actual, "main.cpp:1"),
              1);
}

TEST(CppVisits, EnclosingTemplateArgumentIsNotAssociatedForNestedClass) {
    const auto actual = test::targets_in("namespace app { struct X {}; }\n"
                                         "template<class T> struct Outer { struct Inner {}; };\n"
                                         "namespace app { int f(Outer<X>::Inner); }\n"
                                         "long f(...);\n"
                                         "void run(Outer<app::X>::Inner x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:3") + std::ranges::count(actual, "main.cpp:3"),
              0);
}

TEST(CppVisits, DependentMemberAliasAssociatesItsSubstitutedType) {
    const auto actual = test::targets_in("namespace app { struct X {};\n"
                                         "void f(X); }\n"
                                         "template<class T> struct Outer { using Alias = T; };\n"
                                         "void f(...);\n"
                                         "void run(Outer<app::X>::Alias x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:2") + std::ranges::count(actual, "main.cpp:2"),
              1);
}

TEST(CppVisits, DefaultedMemberAliasAssociatesItsSubstitutedType) {
    const auto actual =
        test::targets_in("namespace app { struct X {};\n"
                         "void f(X); }\n"
                         "template<class T = app::X> struct Outer { using Alias = T; };\n"
                         "void f(...);\n"
                         "void run(Outer<>::Alias x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:2") + std::ranges::count(actual, "main.cpp:2"),
              1);
}

TEST(CppVisits, CommentAfterTemplateDoesNotAssociateEnclosingArgument) {
    const auto actual =
        test::targets_in("namespace app { struct X {}; }\n"
                         "template<class T> struct Outer { struct Inner {}; };\n"
                         "namespace app { int f(Outer<X>::Inner); }\n"
                         "long f(...);\n"
                         "void run(Outer<app::X> /*comment*/ ::Inner x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:3") + std::ranges::count(actual, "main.cpp:3"),
              0);
}

TEST(CppVisits, DecltypeCommentParenthesisAssociatesValueType) {
    const auto actual =
        test::targets_in("namespace app { struct X {}; X value; void f(...); }\n"
                         "template<class T> struct Box {};\n"
                         "void run(Box<decltype(/* ) */ app::value)> x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:1") + std::ranges::count(actual, "main.cpp:1"),
              1);
}

TEST(CppVisits, QualifiedDependentMemberAliasAssociatesSubstitutedType) {
    const auto actual =
        test::targets_in("namespace app { struct X {};\n"
                         "void f(...); }\n"
                         "namespace unrelated { void f(...); }\n"
                         "template<class T> struct Outer { using Alias = T; };\n"
                         "template<class T> struct Box {};\n"
                         "void run(Box<Outer<app::X>::Alias const&> x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 1);
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:3") + std::ranges::count(actual, "main.cpp:3"),
              0);
}

TEST(CppVisits, MemberAliasDoesNotAssociateUnusedEnclosingArgument) {
    const auto actual =
        test::targets_in("namespace app { struct X {};\n"
                         "void f(...); }\n"
                         "namespace result { struct Y {};\n"
                         "void f(Y); }\n"
                         "template<class T> struct Outer { using Alias = result::Y; };\n"
                         "void run(Outer<app::X>::Alias const& x) { f(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:2") + std::ranges::count(actual, "main.cpp:2"),
              0);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:4"), 1);
}

TEST(CppVisits, UnicodeTemplateArgumentAssociatesNamespace) {
    for (const std::string type :
         {"app::Café", "decltype(app::café)", "decltype(app /* comment */ :: café)",
          "decltype(:: app :: café)"}) {
        const std::string prefix = "namespace app { struct Café {}; struct X {}; X café; "
                                   "template<class T> void inspect(T) {} }\n"
                                   "namespace other { template<class T> void inspect(T) {} }\n"
                                   "template<class T> struct Box {};\nvoid run(Box<";
        const auto actual = test::targets_in(prefix + type + "> x) { inspect(x); }\n");
        EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 1);
        EXPECT_FALSE(std::ranges::count(actual, "main.cpp:2") ||
                     std::ranges::count(actual, "? main.cpp:2"));
    }
}

TEST(CppVisits, FunctionTypeInTypePackAssociatesNamespaceCertainly) {
    const auto actual = test::targets_in("namespace app { struct X {};\n"
                                         "template<class T> void inspect(T) {} }\n"
                                         "template<class... T> struct Box {};\n"
                                         "void run(Box<int, void(app::X)> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 1);
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:2"), 0);
}

TEST(CppVisits, UnknownTypeInTypePackKeepsAssociatedNamespaceUncertain) {
    const auto actual =
        test::targets_in("namespace app { struct X {};\n"
                         "template<class T> void inspect(T) {} }\n"
                         "template<class... T> struct Box {};\n"
                         "void run(Box<Missing, void(app::X)> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 0);
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:2"), 1);
}

TEST(CppVisits, BuiltinCommaWithClassOperandAssociatesResultNamespace) {
    const auto actual =
        test::targets_in("namespace app { struct X {}; X value;\n"
                         "template<class T> void inspect(T) {} }\n"
                         "template<class T> struct Box {};\n"
                         "void run(Box<decltype((0, app::value))> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 1);
}

TEST(CppVisits, OverloadedCommaDoesNotAssociateOperandNamespace) {
    const auto actual =
        test::targets_in("namespace app { struct X {}; X value; int operator,(int, X&);\n"
                         "template<class T> void inspect(T) {} }\n"
                         "template<class T> struct Box {};\n"
                         "void inspect(...);\n"
                         "void run(Box<decltype((0, app::value))> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 0);
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:2"), 0);
}

TEST(CppVisits, HiddenFriendCommaDoesNotAssociateOperandNamespace) {
    const auto actual =
        test::targets_in("namespace app { struct X { friend int operator,(int, X&); }; X value;\n"
                         "template<class T> void inspect(T) {} }\n"
                         "template<class T> struct Box {};\n"
                         "void inspect(...);\n"
                         "void run(Box<decltype((0, app::value))> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 0);
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:2"), 0);
}

TEST(CppVisits, HiddenFriendCommaAssociatesReturnTypeNamespace) {
    const auto actual = test::targets_in(
        "namespace result { struct Y {}; template<class T> void inspect(T) {} }\n"
        "namespace app { struct X { friend result::Y operator,(int, X&); }; X value; }\n"
        "template<class T> struct Box {};\n"
        "void run(Box<decltype((0, app::value))> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 1);
}

TEST(CppVisits, UnrelatedHiddenFriendCommaDoesNotAssociateReturnTypeNamespace) {
    const auto actual =
        test::targets_in("namespace result { struct Y {}; template<class T> void inspect(T) {} }\n"
                         "namespace app { struct X {}; X value;\n"
                         "struct Other { friend result::Y operator,(int, X&); }; }\n"
                         "template<class T> struct Box {};\n"
                         "void run(Box<decltype((0, app::value))> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 0);
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:1"), 0);
}

TEST(CppVisits, HiddenFriendCommaCompetesWithNonviableOverload) {
    const auto actual = test::targets_in(
        "namespace result { struct Y {}; template<class T> void inspect(T) {} }\n"
        "namespace wrong { struct Z {}; template<class T> void inspect(T) {} }\n"
        "namespace app { struct X { friend result::Y operator,(int, X&); }; X value;\n"
        "wrong::Z operator,(const char*, X&); }\n"
        "template<class T> struct Box {};\n"
        "void run(Box<decltype((0, app::value))> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 1);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 0);
}

TEST(CppVisits, HiddenFriendCommaIsNotFoundByOrdinaryLookup) {
    const auto actual =
        test::targets_in("namespace result { struct Y {}; template<class T> void inspect(T) {} }\n"
                         "namespace app { struct X {}; X value;\n"
                         "struct Other { friend result::Y operator,(int, X&); };\n"
                         "template<class T> struct Box {};\n"
                         "void run(Box<decltype((0, value))> x) { inspect(x); } }\n",
                         "main.cpp:app::run");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 0);
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:1"), 0);
}

TEST(CppVisits, HiddenFriendCommaSelectsDoubleLiteralOverload) {
    const auto actual = test::targets_in(
        "namespace result { struct Y {}; template<class T> void inspect(T) {} }\n"
        "namespace wrong { struct Z {}; template<class T> void inspect(T) {} }\n"
        "namespace app { struct X { friend result::Y operator,(double, X&); }; X value;\n"
        "wrong::Z operator,(const char*, X&); }\n"
        "template<class T> struct Box {};\n"
        "void run(Box<decltype((1.5, app::value))> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 1);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 0);
}

TEST(CppVisits, HiddenFriendCommaHexLiteralWithoutTargetIsUncertain) {
    const auto actual = test::targets_in(
        "namespace result { struct Y {}; template<class T> void inspect(T) {} }\n"
        "namespace wrong { struct Z {}; template<class T> void inspect(T) {} }\n"
        "namespace app { struct X { friend result::Y operator,(unsigned int, X&); }; X value;\n"
        "wrong::Z operator,(int, X&); }\n"
        "template<class T> struct Box {};\n"
        "void run(Box<decltype((0xffffffff, app::value))> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 0);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 0);
}

TEST(CppVisits, HiddenFriendCommaOctalSmallValueSelectsInt) {
    const auto actual = test::targets_in(
        "namespace result { struct Y {}; template<class T> void inspect(T) {} }\n"
        "namespace wrong { struct Z {}; template<class T> void inspect(T) {} }\n"
        "namespace app { struct X { friend result::Y operator,(int, X&); }; X value;\n"
        "wrong::Z operator,(unsigned int, X&); }\n"
        "template<class T> struct Box {};\n"
        "void run(Box<decltype((040000, app::value))> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 1);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 0);
}

TEST(CppVisits, HiddenFriendCommaLargeDecimalWithoutTargetIsUncertain) {
    const auto actual = test::targets_in(
        "namespace result { struct Y {}; template<class T> void inspect(T) {} }\n"
        "namespace wrong { struct Z {}; template<class T> void inspect(T) {} }\n"
        "namespace app { struct X { friend result::Y operator,(int, X&); }; X value;\n"
        "wrong::Z operator,(long, X&); }\n"
        "template<class T> struct Box {};\n"
        "void run(Box<decltype((2147483648, app::value))> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 0);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 0);
}

TEST(CppVisits, HiddenFriendCommaSelectsLongLongLiteralOverload) {
    const auto actual = test::targets_in(
        "namespace result { struct Y {}; template<class T> void inspect(T) {} }\n"
        "namespace wrong { struct Z {}; template<class T> void inspect(T) {} }\n"
        "namespace app { struct X { friend result::Y operator,(long long, X&); }; X value;\n"
        "wrong::Z operator,(int, X&); }\n"
        "template<class T> struct Box {};\n"
        "void run(Box<decltype((1LL, app::value))> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 1);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 0);
}

TEST(CppVisits, HiddenFriendCommaSelectsUnsignedLiteralOverload) {
    const auto actual = test::targets_in(
        "namespace result { struct Y {}; template<class T> void inspect(T) {} }\n"
        "namespace wrong { struct Z {}; template<class T> void inspect(T) {} }\n"
        "namespace app { struct X { friend result::Y operator,(unsigned int, X&); }; X value;\n"
        "wrong::Z operator,(int, X&); }\n"
        "template<class T> struct Box {};\n"
        "void run(Box<decltype((1u, app::value))> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 1);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 0);
}

TEST(CppVisits, HiddenFriendCommaSelectsExponentFloatLiteralOverload) {
    const auto actual = test::targets_in(
        "namespace result { struct Y {}; template<class T> void inspect(T) {} }\n"
        "namespace wrong { struct Z {}; template<class T> void inspect(T) {} }\n"
        "namespace app { struct X { friend result::Y operator,(float, X&); }; X value;\n"
        "wrong::Z operator,(double, X&); }\n"
        "template<class T> struct Box {};\n"
        "void run(Box<decltype((1e2f, app::value))> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 1);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 0);
}

TEST(CppVisits, HiddenFriendCommaSelectsFloatLiteralOverload) {
    const auto actual = test::targets_in(
        "namespace result { struct Y {}; template<class T> void inspect(T) {} }\n"
        "namespace wrong { struct Z {}; template<class T> void inspect(T) {} }\n"
        "namespace app { struct X { friend result::Y operator,(float, X&); }; X value;\n"
        "wrong::Z operator,(double, X&); }\n"
        "template<class T> struct Box {};\n"
        "void run(Box<decltype((1.0f, app::value))> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 1);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 0);
}

TEST(CppVisits, HiddenFriendCommaSelectsBoolLiteralOverload) {
    const auto actual = test::targets_in(
        "namespace result { struct Y {}; template<class T> void inspect(T) {} }\n"
        "namespace app { struct X { friend result::Y operator,(bool, X&); }; X value; }\n"
        "template<class T> struct Box {};\n"
        "void run(Box<decltype((true, app::value))> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 1);
}

TEST(CppVisits, HiddenFriendOrdinaryFunctionIsInvisibleWithoutAdl) {
    const auto actual = test::targets_in("namespace app {\n"
                                         "struct X { friend void hidden(int); };\n"
                                         "void run() { hidden(1); } }\n",
                                         "main.cpp:app::run");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 0);
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:2"), 0);
}

TEST(CppVisits, HiddenFriendOrdinaryAdlCompetesWithNonviableFriend) {
    const auto actual = test::targets_in("namespace app {\n"
                                         "struct X {\n"
                                         "friend void hidden(X, int);\n"
                                         "friend void hidden(X, int, int);\n"
                                         "};\n"
                                         "void run(X x) { hidden(x, 1); } }\n",
                                         "main.cpp:app::run");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:3"), 1);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:4"), 0);
}

TEST(CppVisits, HiddenFriendOrdinaryAdlCompetesWithViableFriend) {
    const auto actual = test::targets_in("namespace app {\n"
                                         "struct X {\n"
                                         "friend void hidden(X, int);\n"
                                         "friend void hidden(X, double);\n"
                                         "};\n"
                                         "void run(X x) { hidden(x, 1); } }\n",
                                         "main.cpp:app::run");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:3"), 1);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:4"), 0);
}

TEST(CppVisits, HiddenFriendUnknownArgumentDoesNotShiftLiteralPosition) {
    const auto actual = test::targets_in("namespace app {\n"
                                         "struct X {\n"
                                         "friend void hidden(X, int, double);\n"
                                         "friend void hidden(X, double, int);\n"
                                         "};\n"
                                         "void run(X x) { hidden(x, missing(), 1); } }\n",
                                         "main.cpp:app::run");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:3"), 0);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:4"), 0);
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:3"), 1);
    EXPECT_EQ(std::ranges::count(actual, "? main.cpp:4"), 1);
}

TEST(CppVisits, HiddenFriendOrdinaryFunctionFoundByAdl) {
    const auto actual = test::targets_in("namespace app {\n"
                                         "struct X { friend void hidden(X); };\n"
                                         "void run(X x) { hidden(x); } }\n",
                                         "main.cpp:app::run");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 1);
}

TEST(CppVisits, FriendRedeclarationVisibleToOrdinaryLookup) {
    const auto actual = test::targets_in("namespace app {\n"
                                         "struct X { friend void hidden(int); };\n"
                                         "void hidden(int);\n"
                                         "void run() { hidden(1); } }\n",
                                         "main.cpp:app::run");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:3"), 1);
}

TEST(CppVisits, HiddenFriendCommaAcceptsNullPointerConversion) {
    const auto actual = test::targets_in(
        "namespace result { struct Y {}; template<class T> void inspect(T) {} }\n"
        "namespace app { struct X { friend result::Y operator,(const char*, X&); }; X value; }\n"
        "template<class T> struct Box {};\n"
        "void run(Box<decltype((0, app::value))> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 1);
}

TEST(CppVisits, HiddenFriendCommaSelectsBoolAgainstNonviablePointer) {
    const auto actual = test::targets_in(
        "namespace result { struct Y {}; template<class T> void inspect(T) {} }\n"
        "namespace wrong { struct Z {}; template<class T> void inspect(T) {} }\n"
        "namespace app { struct X { friend result::Y operator,(bool, X&); }; X value;\n"
        "wrong::Z operator,(const char*, X&); }\n"
        "template<class T> struct Box {};\n"
        "void run(Box<decltype((false, app::value))> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 1);
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 0);
}

TEST(CppVisits, HiddenFriendCommaAdlFindsFriendFromOtherNamespace) {
    const auto actual = test::targets_in(
        "namespace result { struct Y {}; template<class T> void inspect(T) {} }\n"
        "namespace app { struct X { friend result::Y operator,(int, X&); }; X value; }\n"
        "template<class T> struct Box {}; namespace client {\n"
        "void run(Box<decltype((0, app::value))> x) { inspect(x); } }\n",
        "main.cpp:client::run");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 1);
}

TEST(CppVisits, HiddenFriendOnAssociatedBase) {
    const auto actual = test::targets_in("namespace app {\n"
                                         "struct Base { friend void hidden(Base); };\n"
                                         "struct Derived : Base {};\n"
                                         "void run(Derived x) { hidden(x); } }\n",
                                         "main.cpp:app::run");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:2"), 1);
}

TEST(CppVisits, HiddenFriendCommaOnAssociatedBase) {
    const auto actual = test::targets_in(
        "namespace result { struct Y {}; template<class T> void inspect(T) {} }\n"
        "namespace app { struct Base { friend result::Y operator,(int, Base&); };\n"
        "struct Derived : Base {}; Derived value; }\n"
        "template<class T> struct Box {};\n"
        "void run(Box<decltype((0, app::value))> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 1);
}
