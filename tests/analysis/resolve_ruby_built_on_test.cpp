// A constant in a Ruby class whose superclass nothing proves (ruby_built_on.cpp): any class of
// that name, and whatever it is built on, may hold it.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

void expect(const std::string& found, const std::string& line) {
    EXPECT_NE(found.find(line + "\n"), std::string::npos) << line << "\n in\n" << found;
}

// Every test file of a project has a class on the same `TestCase`, and what that may be built on
// is the same for all of them. Rails: 34 s to index, and 8 s of it left.
TEST(RubyBuiltOn, WhatABasesNameMayStandForIsWalkedOnceForAllFiles) {
    const auto examined = [](int files) {
        Files all;
        std::string bases = "module Checks\n  class TestCase < Base0\n  end\nend\n"
                            "module Mail\n  class TestCase < Base0\n  end\nend\n";
        for (int i = 0; i < 100; ++i) {
            bases +=
                "class Base" + std::to_string(i) + " < Base" + std::to_string(i + 1) + "\nend\n";
        }
        all.emplace("bases.rb", bases);
        for (int i = 0; i < files; ++i) {
            const auto n = std::to_string(i);
            all.emplace("t" + n + ".rb", "class T" + n +
                                             " < TestCase\n  def f\n    One.new\n"
                                             "    Two.new\n  end\nend\n");
        }
        graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, all);
        return g.resolver().stats().candidates_examined;
    };
    EXPECT_LT(examined(60) - examined(30), 30U * 40U) << "a hundred classes each, walked again";
}

// Nothing says which `TestCase` a test is on: one of them, or what one is built on, may have the
// constant, and then the top level's is no certain answer.
TEST(RubyBuiltOn, AConstantFarUpAnUnprovenBaseLeavesTheTopLevelsInDoubt) {
    const auto found = edges(
        {{"bases.rb", "module Checks\n  class TestCase < Far\n  end\nend\n"
                      "module Mail\n  class TestCase\n  end\nend\n"
                      "class Far\n  Held = Struct.new(:a)\nend\n"},
         {"top.rb", "class Held\nend\nclass Free\nend\n"},
         {"t1.rb", "class T1 < TestCase\n  def f\n    Held.new\n    Free.new\n  end\nend\n"},
         {"t2.rb", "class T2 < TestCase\n  def f\n    Held.new\n    Free.new\n  end\nend\n"}});
    for (const std::string test : {"t1.rb:T1", "t2.rb:T2"}) {
        expect(found, test + "::f -instantiates[name_unique]-> top.rb:Free");
        for (const std::string held : {"bases.rb:Far::Held", "top.rb:Held"}) {
            expect(found, test + "::f -instantiates_candidate[heuristic of 2]-> " + held);
        }
    }
}

/// `count` modules that each have a `Base`: more than a walk reads.
std::string bases(int count) {
    std::string out;
    for (int i = 0; i < count; ++i) {
        out += "module M" + std::to_string(i) + "\n  class Base\n  end\nend\n";
    }
    return out;
}

const std::string kTest = "class T < Lib::Base\n  def f\n    Shop::Till.new\n  end\nend\n";

// Three of four constant paths in the tests of Rails: `ActiveSupport::TimeZone` in a class on some
// `TestCase`. No class of the project has an `ActiveSupport` of its own, whatever that base is.
TEST(RubyBuiltOn, AConstantThatNoClassHoldsIsTheTopLevels) {
    const auto found = edges({{"bases.rb", bases(300)},
                              {"till.rb", "module Shop\n  class Till\n  end\nend\n"},
                              {"t.rb", kTest}});
    expect(found, "t.rb:T::f -instantiates[resolved]-> till.rb:Shop::Till");
}

// Some class has a `Shop` of its own, and the bases were too many to read.
TEST(RubyBuiltOn, WhereABaseMayHoldItTheTopLevelsIsAGuess) {
    const auto found = edges({{"bases.rb", bases(300)},
                              {"other.rb", "class Mall\n  module Shop\n  end\nend\n"},
                              {"till.rb", "module Shop\n  class Till\n  end\nend\n"},
                              {"t.rb", kTest}});
    expect(found, "t.rb:T::f -instantiates_candidate[heuristic of 1]-> till.rb:Shop::Till");
}

} // namespace
