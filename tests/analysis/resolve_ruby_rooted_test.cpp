// `::Bank` in Ruby: the top level's, whatever is nearer (RubyLookup::rooted).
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

void expect_none(const std::string& found, const std::string& part) {
    EXPECT_EQ(found.find(part), std::string::npos) << part << "\n in\n" << found;
}

/// A Bank of the top level, and one nearer to whoever stands in Admin.
const Files kBanks{
    {"bank.rb", "class Bank\n  LIMIT = 1\n  class Desk\n    def self.open\n    end\n  end\n"
                "  def self.find\n  end\n  def find\n  end\nend\n"},
    {"admin.rb", "module Admin\n  class Bank\n    LIMIT = 2\n    class Desk\n    end\n"
                 "    def self.find\n    end\n  end\nend\n"}};

/// `Admin::Job#run`, that is `line`.
std::string in_admin(const std::string& line, const Files& more = {}) {
    auto files = kBanks;
    files["job.rb"] =
        "module Admin\n  class Job\n    def run(x)\n      " + line + "\n    end\n  end\nend\n";
    files.insert(more.begin(), more.end());
    return edges(files);
}

const std::string kJob = "job.rb:Admin::Job::run -";

TEST(RubyRooted, AConstantIsTheTopLevelsWhereverItIsWritten) {
    for (const std::string line :
         {"::Bank", "raise ::Bank", "x.is_a?(::Bank)", "[::Bank]", "!::Bank", "x = ::Bank",
          "{ a: ::Bank }", "{ :a =>::Bank }", "puts x, ::Bank", "x == ::Bank ? 1 : 2",
          "case x\n      when ::Bank then 1\n      end", "\"#{::Bank}\"", "x\n      ::Bank"}) {
        SCOPED_TRACE(line);
        const auto found = in_admin(line);
        expect(found, kJob + "references[resolved]-> bank.rb:Bank");
        expect_none(found, "-> admin.rb:Admin::Bank");
    }
    expect(in_admin("Bank"), kJob + "references[resolved]-> admin.rb:Admin::Bank");
}

TEST(RubyRooted, WhatIsInItAndWhatItIsAskedFor) {
    expect(in_admin("::Bank::LIMIT"), kJob + "references[resolved]-> bank.rb:Bank::LIMIT");
    expect(in_admin("::Bank::LIMIT"), kJob + "references[resolved]-> bank.rb:Bank");
    expect(in_admin("::Bank.new"), kJob + "instantiates[resolved]-> bank.rb:Bank");
    expect(in_admin("::Bank::Desk.new"), kJob + "instantiates[resolved]-> bank.rb:Bank::Desk");
    // The class's own `find`, not that of what it makes.
    const auto called = in_admin("::Bank.find");
    expect(called, kJob + "calls[resolved]-> bank.rb:Bank::find");
    expect_none(called, "-> admin.rb");
    expect_none(called, "_candidate");
    expect(in_admin("::Bank::Desk.open"), kJob + "calls[resolved]-> bank.rb:Bank::Desk::open");
}

TEST(RubyRooted, AClassIsBuiltOnOne) {
    const auto found =
        in_admin("audit", {{"desk.rb", "module Admin\n  class Vault < ::Bank\n  end\n"
                                       "  class Till < ::Bank::Desk\n    include ::Loud\n  end\n"
                                       "end\nmodule Loud\nend\nmodule Admin::Loud\nend\n"}});
    expect(found, "desk.rb:Admin::Vault -extends[resolved]-> bank.rb:Bank");
    expect(found, "desk.rb:Admin::Till -extends[resolved]-> bank.rb:Bank::Desk");
    expect(found, "desk.rb:Admin::Till -extends[resolved]-> desk.rb:Loud");
    // What it inherits is known.
    expect(in_admin("Vault.find", {{"vault.rb", "class Admin::Vault < ::Bank\nend\n"}}),
           kJob + "calls[resolved]-> bank.rb:Bank::find");
}

TEST(RubyRooted, NoneOfTheTopLevelIsNoneOfAModules) {
    for (const std::string line : {"::Desk", "::Desk.new", "::Desk::LIMIT", "::Job"}) {
        SCOPED_TRACE(line);
        expect_none(in_admin(line), "job.rb:Admin::Job::run -");
    }
    // What nobody here has seen may have an `open` of its own.
    expect_none(in_admin("::Desk.open"), kJob + "calls[");
}

TEST(RubyRooted, OneALibraryIsCalledAfterIsAGuess) {
    const Files gem{{"Gemfile", "gem 'bank'\n"}};
    expect_none(in_admin("::Bank", gem), kJob + "references[");
    expect(in_admin("::Bank", gem), kJob + "references_candidate[heuristic of 1]-> bank.rb:Bank");
}

// With no space before it the `::` joins: a constant of what stands there.
TEST(RubyRooted, BehindANameItIsAPath) {
    expect(in_admin("Bank::Desk"), kJob + "references[resolved]-> admin.rb:Admin::Bank::Desk");
    for (const std::string line : {"x::Bank", "x()::Bank", "x[0]::Bank"}) {
        SCOPED_TRACE(line);
        expect_none(in_admin(line), kJob + "references[");
    }
}

} // namespace
