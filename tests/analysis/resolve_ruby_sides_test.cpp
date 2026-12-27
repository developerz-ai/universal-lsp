// `def self.call` beside `def call`: which of the two a Ruby call is of (RubyLookup::ask).
#include "edges_from.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <ostream>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

/// The methods called `method` that those called `caller` call, by line, for two of one
/// class have one name: "certain rec.rb:2", or "candidate rec.rb:2, candidate rec.rb:6".
std::string called(const Files& files, std::string_view caller, std::string_view method) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, files);
    const auto& r = g.resolver();
    std::string out;
    for (resolve::FileId f = 0; f < r.file_end(); ++f) {
        const auto& from = r.surface(f);
        for (const auto& e : r.edges(f)) {
            if (e.from_def == extract::kNone || e.to.def == extract::kNone ||
                from.str(from.defs.name[e.from_def]) != caller) {
                continue;
            }
            const auto& to = r.surface(e.to.file);
            if (to.str(to.defs.name[e.to.def]) == method) {
                out += out.empty() ? "" : ", ";
                out += graph::is_candidate(e.kind) ? "candidate " : "certain ";
                out += std::string(r.path(e.to.file)) + ":" +
                       std::to_string(to.defs.range[e.to.def].start_line + 1);
            }
        }
    }
    return out;
}

struct SideCase {
    const char* what;
    Files files;
    std::string_view method;
    std::string expected;
};

void PrintTo(const SideCase& c, std::ostream* out) {
    *out << c.what;
}

class RubySides : public testing::TestWithParam<SideCase> {};

TEST_P(RubySides, AreToldApart) {
    EXPECT_EQ(called(GetParam().files, "go", GetParam().method), GetParam().expected);
}

/// `body` in `def go` of a class User, beside a service object: its class method is on
/// line 2, the instance's on line 6.
SideCase rec(const char* what, const std::string& body, const std::string& expected) {
    return {what,
            {{"rec.rb", "class Rec\n  def self.call(x) = new(x).call\n"
                        "  def initialize(x)\n    @x = x\n  end\n  def call = @x\nend\n"},
             {"sub.rb", "class Sub < Rec\nend\n"},
             {"user.rb", "class User\n  def go\n    " + body + "\n  end\nend\n"}},
            "call",
            expected};
}

/// A class C < Base with `methods` from line 2 on.
SideCase bare(const char* what, const std::string& methods, std::string_view method,
              const std::string& expected) {
    return {what,
            {{"base.rb", "class Base\n  def status\n  end\n  def self.open\n  end\nend\n"},
             {"c.rb", "class C < Base\n" + methods + "end\n"}},
            method,
            expected};
}

const std::string kBoth = "  def self.status\n  end\n  def status\n  end\n";
const std::string kGuess = "candidate rec.rb:2, candidate rec.rb:6";

// What a framework runs is the instance's method, whatever the class has beside it.
TEST(RubySidesOfARun, IsTheInstances) {
    const Files jobs{
        {"job.rb", "class Job\n  def self.perform\n  end\n  def perform\n  end\nend\n"},
        {"use.rb", "class Use\n  def go\n    Job.perform_later\n  end\n"
                   "  def run\n    Job.perform\n  end\nend\n"}};
    EXPECT_EQ(called(jobs, "go", "perform"), "certain job.rb:4");
    EXPECT_EQ(called(jobs, "run", "perform"), "certain job.rb:2");
}

INSTANTIATE_TEST_SUITE_P(
    Calls, RubySides,
    ::testing::Values(
        rec("a class", "Rec.call(1)", "certain rec.rb:2"),
        rec("a class that inherits it", "Sub.call(1)", "certain rec.rb:2"),
        rec("an instance", "Rec.new(1).call", "certain rec.rb:6"),
        rec("a variable that holds one", "x = Rec.new(1)\n    x.call", "certain rec.rb:6"),
        // Nothing here says what `rec` is, nor what a class called `Other` has.
        rec("anything", "rec.call", kGuess), rec("a class not here", "Other.call(1)", kGuess),
        bare("in an instance method", kBoth + "  def go\n    status\n  end\n", "status",
             "certain c.rb:4"),
        bare("in a class method", kBoth + "  def self.go\n    status\n  end\n", "status",
             "certain c.rb:2"),
        bare("on self", kBoth + "  def self.go\n    self.status\n  end\n", "status",
             "certain c.rb:2"),
        bare("the class's own hides nothing an instance inherits",
             "  def self.status\n  end\n  def go\n    status\n  end\n", "status",
             "certain base.rb:2"),
        bare("an instance has no `def self.open`", "  def go\n    open\n  end\n", "open", ""),
        bare("nor has `self` there", "  def self.tally\n  end\n  def go\n    self.tally\n  end\n",
             "tally", "candidate c.rb:2"),
        bare("a class method inherits one", "  def self.go\n    open\n  end\n", "open",
             "certain base.rb:4")));

// In a class body `self` is the class: `setup do` runs a method of the class, wherever that is,
// and `def setup` of its base is none.
TEST(RubySides, ACallInAClassBodyMeansNoMethodOfAnInstanceForCertain) {
    const std::string base = "class BaseTest < Minitest::Test\n  def setup\n  end\n"
                             "  def self.open\n  end\nend\nclass TillTest < BaseTest\n  ";
    for (const std::string call : {"setup do\n    @x = 1\n  end", "setup :foo", "setup"}) {
        EXPECT_EQ(test::edges_from({{"till_test.rb", base + call + "\nend\n"}}, "TillTest"),
                  "till_test.rb:BaseTest::setup?")
            << call;
    }
    EXPECT_EQ(test::edges_from({{"till_test.rb", base + "open\nend\n"}}, "TillTest"),
              "till_test.rb:BaseTest::open");
}

// A module's method is of the instances of who includes it, and of who extends it itself.
TEST(RubyModules, AConcernsClassMethodReachesThoseOfWhoIncludesIt) {
    EXPECT_EQ(called({{"c.rb", "class C\n  include Findable\n  def self.status\n  end\nend\n"},
                      {"m.rb", "module Findable\n  class_methods do\n    def go\n"
                               "      status\n    end\n  end\nend\n"}},
                     "go", "status"),
              "certain c.rb:3");
}

} // namespace
