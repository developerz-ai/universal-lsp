// How an operator, a conversion and a destructor are named, and read in what somebody asks.
#include "analysis/extract/operator_names.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using ulsp::analysis::extract::asked_operator;
using ulsp::analysis::extract::operator_in;
using ulsp::analysis::extract::operator_key;
using ulsp::analysis::extract::operator_lookups;
using ulsp::analysis::extract::operator_spelling;

TEST(OperatorNames, OneSpellingForEveryWayToSpaceIt) {
    const std::vector<std::pair<std::string_view, std::string_view>> all{
        {"operator ==", "operator=="},
        {"operator\n  [ ]", "operator[]"},
        {"operator ( )", "operator()"},
        {"operator new []", "operator new[]"},
        {"operator \"\" _km", "operator\"\"_km"},
        {"operator\"\"_km", "operator\"\"_km"},
        {"operator  bool", "operator bool"},
        {"operator const char *", "operator const char*"},
        {"operator char*const", "operator char* const"},
        {"operator /* why */ T &", "operator T&"},
        {"operator // why\n bool", "operator bool"},
        {"operator std :: map<K,V>", "operator std::map<K, V>"},
        {"operator ::shop::Till", "operator ::shop::Till"},
        {"operator::shop::Till", "operator ::shop::Till"},
        {"operator \\\n int", "operator int"},
        {"~ Till", "~Till"},
        {"==", "=="},
    };
    for (const auto& [written, name] : all) {
        EXPECT_EQ(operator_spelling(written), name) << written;
        EXPECT_EQ(operator_spelling(name), name) << "said again";
    }
}

TEST(OperatorNames, ASignIsTheSameWithAndWithoutTheWord) {
    EXPECT_EQ(operator_key("operator=="), "==");
    EXPECT_EQ(operator_key("=="), "==");
    for (const std::string_view name : {"operator bool", "operator new", "~Till", "operators",
                                        "operator", "operator_", "run", "operator\"\"_km"}) {
        EXPECT_EQ(operator_key(name), name);
    }
}

TEST(OperatorNames, IsLookedUpUnderBothItsNames) {
    using Names = std::vector<std::string>;
    EXPECT_EQ(operator_lookups("operator=="), (Names{"operator==", "=="}));
    EXPECT_EQ(operator_lookups("=="), (Names{"operator==", "=="}));
    EXPECT_EQ(operator_lookups("operator bool"), Names{"operator bool"});
    EXPECT_EQ(operator_lookups("~Till"), Names{"~Till"});
}

/// What is behind it has separators that end no owner.
TEST(OperatorNames, StartsWhereTheWordStandsAlone) {
    EXPECT_EQ(operator_in("shop::Till::operator std::string"), 12U);
    EXPECT_EQ(operator_in("Box<T>::operator<"), 8U);
    EXPECT_EQ(operator_in("operator()"), 0U);
    for (const std::string_view name : {"operators::run", "my_operator::run", "shop::operator_name",
                                        "shop::~Till", "shop::operator", ""}) {
        EXPECT_EQ(operator_in(name), std::string_view::npos) << name;
    }
}

/// `owner|name|what follows it`; "" for no operator.
std::string read(std::string_view text) {
    const auto asked = asked_operator(text);
    if (!asked) {
        return "";
    }
    return (asked->file.empty() ? "" : asked->file + ":") + (asked->rooted ? "::" : "") +
           asked->owner + "|" + asked->name + "|" + std::string(text.substr(asked->size)) +
           (asked->bare ? " bare" : "") + (asked->maybe_words ? " words?" : "");
}

TEST(OperatorNames, IsReadAsAPersonTypesIt) {
    const std::vector<std::pair<std::string_view, std::string_view>> all{
        {"operator[]", "|operator[]|"},
        {"operator ==", "|operator==|"},
        {"operator [ ]", "|operator[]|"},
        {"Till::operator ( ) (int)", "Till|operator()| (int)"},
        {"operator,", "|operator,|"},
        {"operator,(const Till&)", "|operator,|"},
        {"Till::operator ,(int) const", "Till|operator,| const"},
        {"operator,` do", "|operator,|` do"},
        {"operator,?", "|operator,|?"},
        {"operator->*", "|operator->*|"},
        {"operator<=> of it", "|operator<=>| of it"},
        {"operator()(int, Till<int>)", "|operator()|"},
        {"operator bool()", "|operator bool|"},
        {"operator unsigned long is", "|operator unsigned long| is"},
        {"operator const char * and", "|operator const char*| and"},
        {"operator std::vector<int>&", "|operator std::vector<int>&|"},
        {"operator new[]", "|operator new[]|"},
        {"operator new []", "|operator new[]|"},
        {"operator delete [ ] (void*) is", "|operator delete[]| (void*) is"},
        {"operator new [1]", "|operator new| [1]"},
        {"operator\"\"_km", "|operator\"\"_km|"},
        {"~Till?", "|~Till|?"},
        {"Till::~Till", "Till|~Till|"},
        {"::shop::Till::operator[]", "::shop::Till|operator[]|"},
        {"Box<T, 3>::operator T", "Box<T, 3>|operator T|"},
        {"src/till.cpp:Till::operator/", "src/till.cpp:Till|operator/|"},
        {"till.cpp:operator bool", "till.cpp:|operator bool|"},
        {"Till.==", "Till|==|"},
        {"Till#[]=", "Till|[]=|"},
        {"Till.operator ==", "Till|operator==|"},
        {"==", "|==| bare"},
        {"==.", ""},         // bare, and not all of it
        {".+", "|.+| bare"}, // Swift's and Haskell's may have dots
        {".&.", "|.&.| bare"},
        {"<.>", "|<.>| bare"},
        {"Till..+", "Till|.+|"},
        {"Till.==. It", "Till|==|. It"},
        {"operator Money", "|operator Money| words?"},
        {"operator precedence of it", "|operator precedence| of it words?"},
    };
    for (const auto& [text, want] : all) {
        EXPECT_EQ(read(text), want) << text;
    }
}

TEST(OperatorNames, OtherTextIsNone) {
    for (const std::string_view text : {"",
                                        "operator",
                                        "operators",
                                        "operator, which",
                                        "operator,which",
                                        "operator, (which is rare)",
                                        "operator [ x ]",
                                        "operator_name",
                                        "my_operator[]",
                                        "Till",
                                        "Till::open",
                                        "Till::",
                                        "Till.",
                                        "~5 seconds",
                                        "~/work",
                                        "a.b.c",
                                        "src/till.cpp:12",
                                        "== b",
                                        "a == b",
                                        "#458d02",
                                        "*.ts",
                                        "C#",
                                        "e.g. ==",
                                        "...",
                                        "etc...",
                                        "Till..",
                                        "../till",
                                        "./till",
                                        "run()",
                                        "Till::operator",
                                        "::"}) {
        EXPECT_EQ(read(text), "") << text;
    }
}

} // namespace
