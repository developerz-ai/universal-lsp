// A name that a test framework joins to another: a rename changes every place, or says which it
// does not know and writes nothing. It once renamed the definition alone and broke the tests.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;

struct FrameworkRename {
    std::string test;
    std::string symbol; // `old` in the files is its name
    std::vector<std::pair<std::string, std::string>> files;
    bool proven; // by edges, else the rename is refused
};

void PrintTo(const FrameworkRename& c, std::ostream* out) {
    *out << c.test;
}

const std::string kTill = "#pragma once\nstruct Till {\n  int old(int n);\n};\n";
const std::string kStore = "import pytest\n\n\n@pytest.fixture\ndef old():\n    yield 1\n";

const std::vector<FrameworkRename>& framework_renames() {
    static const std::vector<FrameworkRename> kCases{
        {"GoogleTestFixture",
         "Till::old",
         {{"till.hpp", kTill},
          {"till_test.cpp", "#include \"till.hpp\"\nTEST_F(Till, Opens) {\n  old(5);\n}\n"
                            "TEST_F(Till, Twice) {\n  auto f = [&] { return this->old(6); };\n"
                            "}\n"}},
         true},
        {"UnknownMacro",
         "Till::old",
         {{"till.hpp", kTill},
          {"till_test.cpp", "#include \"till.hpp\"\nMY_CASE(Till, opens) {\n  old(5);\n}\n"}},
         false},
        {"PytestFixture",
         "old",
         {{"tests/conftest.py", kStore},
          {"tests/test_a.py", "import pytest\n\n\ndef test_a(old):\n    old.save(old)\n\n\n"
                              "@pytest.mark.usefixtures(\"old\")\ndef test_b(): ...\n"},
          {"tests/deep/conftest.py", "import pytest\n\n\n@pytest.fixture\ndef ready(old):\n"
                                     "    return [old]\n"}},
         true},
        {"PytestFixtureOfElsewhere",
         "old",
         {{"tests/conftest.py", kStore}, {"apart/test_a.py", "def test_a(old):\n    old.save()\n"}},
         false},
        {"Factory",
         "old",
         {{"spec/factories.rb", "FactoryBot.define do\n  factory :old, class: \"Till\" do\n"
                                "    factory :late\n  end\n  factory :door do\n    old\n"
                                "    association :keeper, factory: :old\n  end\n"
                                "  factory :kid, parent: :old\nend\n"},
          {"app/till.rb", "class Till\nend\n"},
          {"spec/a_spec.rb", "describe \"x\" do\n  let(:t) { create(:old, side: 1) }\n"
                             "  it(\"goes\") { create_list(:old, 2) }\nend\n"},
          {"spec/b_spec.rb", "describe \"y\" do\n  it(\"goes\") { FactoryBot.create('old') }\n"
                             "  it(\"ends\") { ::FactoryBot.build(:old) }\nend\n"}},
         true},
        // Its class would be another one: `factory :fresh` makes a Fresh.
        {"FactoryWhoseNameSaysItsClass",
         "old",
         {{"spec/factories.rb", "FactoryBot.define do\n  factory :old\nend\n"},
          {"app/old.rb", "class Old\nend\n"},
          {"spec/a_spec.rb", "describe \"x\" do\n  it(\"goes\") { create(:old) }\nend\n"}},
         false}};
    return kCases;
}

std::string renamed(std::string text) {
    for (auto at = text.find("old"); at != std::string::npos; at = text.find("old", at)) {
        text.replace(at, 3, "fresh");
    }
    return text;
}

class EngineMcpFrameworkRename : public ulsp::test::McpFixture,
                                 public testing::WithParamInterface<FrameworkRename> {
protected:
    void SetUp() override {
        for (const auto& [path, text] : GetParam().files) {
            spit(repo() / path, text);
        }
        start();
    }
};

TEST_P(EngineMcpFrameworkRename, ChangesAllOrNothing) {
    const auto& files = GetParam().files;
    const auto r = call("rename", R"({"handle":")" + files.front().first + ":" + GetParam().symbol +
                                      R"(","new_name":"fresh","apply":true})");
    const bool applied = r.text.starts_with("status: applied\n");
    EXPECT_EQ(applied, GetParam().proven) << r.text;
    for (const auto& [path, text] : files) {
        EXPECT_EQ(slurp(repo() / path), applied ? renamed(text) : text) << path << '\n' << r.text;
    }
}

INSTANTIATE_TEST_SUITE_P(Frameworks, EngineMcpFrameworkRename,
                         testing::ValuesIn(framework_renames()),
                         [](const auto& test) { return test.param.test; });

const std::string kRequest = "class Request:\n    def __init__(self):\n        self.old = {}\n\n"
                             "    def host(self):\n        return self.old\n";
const std::string kWsgi = "from request import Request\n\n\nclass Wsgi(Request):\n"
                          "    def __init__(self, environ):\n        self.old = environ\n\n"
                          "    def path(self):\n        return self.old\n";

// Two classes assign it, and it is one attribute of the object: two definitions, that no edge ties.
INSTANTIATE_TEST_SUITE_P(
    PythonAttributes, EngineMcpFrameworkRename,
    testing::Values(
        FrameworkRename{
            "OfTheBase", "Request.old", {{"request.py", kRequest}, {"wsgi.py", kWsgi}}, true},
        FrameworkRename{
            "OfTheSubclass", "Wsgi.old", {{"wsgi.py", kWsgi}, {"request.py", kRequest}}, true},
        FrameworkRename{
            "OfOneBetween",
            "Wsgi.old",
            {{"wsgi.py", kWsgi},
             {"request.py", kRequest},
             {"late.py", "from wsgi import Wsgi\n\n\nclass Plain(Wsgi):\n    pass\n\n\n"
                         "class Late(Plain):\n    def go(self):\n        self.old = 1\n"}},
            true},
        FrameworkRename{"ThatTheBaseDeclares",
                        "Wsgi.old",
                        {{"wsgi.py", kWsgi}, {"request.py", "class Request:\n    old: object\n"}},
                        true}),
    [](const auto& test) { return test.param.test; });

class EngineMcpPythonAttributes : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "request.py", kRequest);
        spit(repo() / "wsgi.py", kWsgi);
        spit(repo() / "other.py", "class Other:\n    def set(self):\n        self.old = 1\n");
        start();
    }
};

TEST_F(EngineMcpPythonAttributes, AChangeOfTheBasesReachesWhoReadsTheSubclasss) {
    const auto base = call("impact", R"({"handles":["request.py:Request.old"]})");
    EXPECT_NE(base.text.find("Wsgi.path"), std::string::npos) << base.text;
    EXPECT_EQ(base.text.find("other.py"), std::string::npos) << base.text;
    const auto sub = call("relations", R"({"handle":"wsgi.py:Wsgi.old"})");
    EXPECT_NE(sub.text.find("Request.old"), std::string::npos) << sub.text;
}

class EngineMcpFixtureRename : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "conftest.py", kStore);
        spit(repo() / "test_a.py", "def test_a(old):\n    keep(old=old, by=old.size)\n");
        start();
    }
};

TEST_F(EngineMcpFixtureRename, AKeywordOfTheNameStays) {
    const auto r =
        call("rename", R"({"handle":"conftest.py:old","new_name":"fresh","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(slurp(repo() / "test_a.py"),
              "def test_a(fresh):\n    keep(old=fresh, by=fresh.size)\n");
}

class EngineMcpFactories : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "app/till.rb", "class Till\n  def close\n  end\nend\n");
        spit(repo() / "spec/factories.rb", "FactoryBot.define do\n  factory :till\nend\n");
        spit(repo() / "spec/sale_spec.rb", "describe \"a sale\" do\n  let(:t) { create(:till) }\n  "
                                           "it(\"ends\") { t.close }\nend\n");
        start();
    }
};

TEST_F(EngineMcpFactories, TieASpecToTheClassTheyMake) {
    for (const std::string handle : {"app/till.rb:Till", "app/till.rb:Till::close"}) {
        const auto r = call("impact", R"({"handles":[")" + handle + R"("]})");
        EXPECT_NE(r.text.find("\ntests (1 proven"), std::string::npos) << r.text;
        EXPECT_NE(r.text.find("spec/sale_spec.rb"), std::string::npos) << r.text;
    }
}

TEST_F(EngineMcpFactories, AreNamedWhereARenameOfTheClassLeavesThem) {
    const auto r =
        call("rename", R"({"handle":"app/till.rb:Till","new_name":"Desk","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_NE(r.text.find("spec/factories.rb:2"), std::string::npos) << r.text;
}

class EngineMcpTestTitles : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "till.hpp", kTill);
        spit(repo() / "till_test.cpp", kTest);
        spit(repo() / "test/till_test.exs",
             "defmodule TillTest do\n  use ExUnit.Case\n\n  test \"closes the till\" do\n"
             "    assert Till.close(1)\n  end\nend\n");
        start();
    }

    const std::string kTest = "#include \"till.hpp\"\nTEST_F(Till, Opens) { old(5); }\n";
};

TEST_F(EngineMcpTestTitles, ATestIsSearchedAndAnsweredByItsTitle) {
    const auto opens = call("search", R"({"query":"Till.Opens"})");
    EXPECT_NE(opens.text.find("till_test.cpp:2"), std::string::npos) << opens.text;
    const auto closes = call("search", R"({"query":"closes the till"})");
    EXPECT_NE(closes.text.find("test/till_test.exs:4"), std::string::npos) << closes.text;
    const auto users = call("relations", R"({"handle":"till.hpp:Till::old"})");
    EXPECT_NE(users.text.find("Till.Opens"), std::string::npos) << users.text;
}

TEST_F(EngineMcpTestTitles, ATitleIsNotRenamed) {
    const auto r =
        call("rename", R"({"handle":"till_test.cpp:Till.Opens","new_name":"Closes","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_NE(r.text.find("title"), std::string::npos) << r.text;
    EXPECT_EQ(slurp(repo() / "till_test.cpp"), kTest);
}

} // namespace
