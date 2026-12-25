// What a test framework makes of a test's head: the class whose members its body has
// (gtest's `TEST_F(Till, Opens)`), and the name the test is known by.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <set>
#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;

using Files = std::map<std::string, std::string>;
using Found = std::set<std::string>;

/// What `from` (a qualified name) uses, as "path:name" for a proven edge and "path:name?"
/// for a guess.
Found targets(const Files& files, const std::string& from) {
    CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    Found out;
    for (const auto& e : g.dump_edges()) {
        const auto name = e.find(":" + from + " -");
        const auto to = e.rfind("-> ");
        if (name == std::string::npos || name > to || e.find(" -contains[") != std::string::npos ||
            e.find(" -tests[") != std::string::npos) {
            continue;
        }
        out.insert(e.substr(to + 3) + (e.find("[resolved]") == std::string::npos ? "?" : ""));
    }
    return out;
}

const std::string kTill = "#pragma once\n#include <gtest/gtest.h>\n"
                          "struct Box { int size() const { return 1; } };\n"
                          "class Till : public ::testing::Test {\nprotected:\n"
                          "    int open_till(int cash) { return cash; }\n"
                          "    int cash_ = 0;\n    Box box_;\n};\n";

Files with_till(const std::string& test) {
    return {{"till.hpp", kTill}, {"till_test.cpp", "#include \"till.hpp\"\n" + test}};
}

TEST(CppFixtures, ATestsBodyHasTheMembersOfItsFixture) {
    EXPECT_EQ(targets(with_till("TEST_F(Till, Opens) { cash_ = open_till(box_.size()); }\n"),
                      "Till.Opens"),
              (Found{"till.hpp:Till", "till.hpp:Till::open_till", "till.hpp:Till::cash_",
                     "till.hpp:Till::box_", "till.hpp:Box::size"}));
    EXPECT_EQ(
        targets(with_till("TEST_P(Till, Opens) { this->open_till(this->cash_); }\n"), "Till.Opens"),
        (Found{"till.hpp:Till", "till.hpp:Till::open_till", "till.hpp:Till::cash_"}));
}

TEST(CppFixtures, AFixtureHasWhatItsBasesHave) {
    EXPECT_EQ(
        targets(with_till("class Late : public Till { int late_; };\n"
                          "TEST_F(Late, Opens) { late_ = open_till(1); }\n"),
                "Late.Opens"),
        (Found{"till_test.cpp:Late", "till_test.cpp:Late::late_", "till.hpp:Till::open_till"}));
}

TEST(CppFixtures, AFixtureMayBeAnAlias) {
    EXPECT_EQ(
        targets(with_till("using TillOpens = Till;\n"
                          "TEST_F(TillOpens, Once) { open_till(1); this->cash_ = 1; }\n"),
                "TillOpens.Once"),
        (Found{"till_test.cpp:TillOpens", "till.hpp:Till::open_till", "till.hpp:Till::cash_"}));
}

TEST(CppFixtures, AFixtureIsTheOneOfItsNamespace) {
    const std::string two = "namespace a { struct Till { void run(); };\n"
                            "TEST_F(Till, Runs) { run(); } }\n"
                            "namespace b { struct Till { void run(); };\n"
                            "TEST_F(Till, Runs) { run(); } }\n";
    EXPECT_EQ(targets({{"m.cpp", two}}, "a::Till.Runs"),
              (Found{"m.cpp:a::Till", "m.cpp:a::Till::run"}));
    EXPECT_EQ(targets({{"m.cpp", two}}, "b::Till.Runs"),
              (Found{"m.cpp:b::Till", "m.cpp:b::Till::run"}));
}

TEST(CppFixtures, AMemberHidesWhatIsOutside) {
    EXPECT_EQ(targets(with_till("int open_till(int);\nTEST_F(Till, Opens) { open_till(1); }\n"),
                      "Till.Opens"),
              (Found{"till.hpp:Till", "till.hpp:Till::open_till"}));
    // And a local of the test hides the member.
    EXPECT_EQ(
        targets(with_till("TEST_F(Till, Opens) { int cash_ = 1; cash_ += 1; }\n"), "Till.Opens"),
        Found{"till.hpp:Till"});
}

TEST(CppFixtures, ALambdaAndAClassInTheTestAreInIt) {
    EXPECT_EQ(targets(with_till("TEST_F(Till, Opens) { auto f = [&] { open_till(1); }; f(); }\n"),
                      "Till.Opens"),
              (Found{"till.hpp:Till", "till.hpp:Till::open_till"}));
}

TEST(CppFixtures, OtherFrameworksNameTheirsInAnotherPlace) {
    const Found uses{"till.hpp:Till", "till.hpp:Till::open_till"};
    EXPECT_EQ(targets(with_till("TEST_CASE_METHOD(Till, \"opens\", \"[till]\") {\n"
                                "  SECTION(\"once\") { open_till(1); }\n}\n"),
                      "opens"),
              uses);
    EXPECT_EQ(targets(with_till("TEST_CASE_FIXTURE(Till, \"opens\") { open_till(1); }\n"), "opens"),
              uses);
    EXPECT_EQ(
        targets(with_till("BOOST_FIXTURE_TEST_CASE(opens, Till) { open_till(1); }\n"), "opens"),
        uses);
}

TEST(CppFixtures, ASuiteOfTESTIsNoFixture) {
    // `TEST(Till, ...)`: only a name. Its body is no member of the class `Till`.
    EXPECT_EQ(targets(with_till("int open_till(int);\nTEST(Till, Opens) { open_till(1); }\n"),
                      "Till.Opens"),
              Found{"till_test.cpp:open_till"});
    EXPECT_EQ(targets(with_till("TEST(Till, Opens) { open_till(1); }\n"), "Till.Opens"), Found{});
}

TEST(CppFixtures, AMemberMoreIsFoundWhenTheFixturesFileIsSaved) {
    CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, with_till("TEST_F(Till, Opens) { shut(); }\n"));
    const auto calls = [&] {
        Found out;
        for (const auto& e : g.dump_edges()) {
            if (e.find("Till.Opens -calls[") != std::string::npos) {
                out.insert(e.substr(e.rfind("-> ") + 3));
            }
        }
        return out;
    };
    EXPECT_EQ(calls(), Found{});
    auto grown = kTill;
    grown.insert(grown.find("    int cash_"), "    void shut();\n");
    test::feed(g, "till.hpp", grown); // a member more: whoever may name it asks again
    g.settle();
    EXPECT_EQ(calls(), Found{"till.hpp:Till::shut"});
}

} // namespace
