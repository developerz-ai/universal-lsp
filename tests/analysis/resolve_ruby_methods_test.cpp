// Which method a bare Ruby call, or a call on a class, is (ruby_methods.cpp).
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g;
    test::load(g, files);
    return test::reference_edges(g);
}

void expect(const std::string& found, const std::string& line) {
    EXPECT_NE(found.find(line + "\n"), std::string::npos) << line << "\n in\n" << found;
}

const std::string kHelpers = "module Helpers\n  def ok\n    status\n  end\nend\n";
const std::string kPage = "class Page\n  include Helpers\n  def status\n  end\nend\n";
const std::string kRaw = "class Raw\n  include Helpers\n  def status\n  end\nend\n";

TEST(RubyMethods, AModulesCallIsItsOnlyIncluders) {
    expect(edges({{"h.rb", kHelpers}, {"p.rb", kPage}}),
           "h.rb:Helpers::ok -calls[resolved]-> p.rb:Page::status");
}

TEST(RubyMethods, TwoIncludersAreTwoCandidates) {
    const auto found = edges({{"h.rb", kHelpers}, {"p.rb", kPage}, {"r.rb", kRaw}});
    expect(found, "h.rb:Helpers::ok -calls_candidate[heuristic of 2]-> p.rb:Page::status");
    expect(found, "h.rb:Helpers::ok -calls_candidate[heuristic of 2]-> r.rb:Raw::status");
}

TEST(RubyMethods, IncludersSharingOneMethodAgree) {
    const std::string base = "class Base\n  def status\n  end\nend\n";
    const std::string one = "class One < Base\n  include Helpers\nend\n";
    const std::string two = "class Two < Base\n  include Helpers\nend\n";
    expect(edges({{"h.rb", kHelpers}, {"b.rb", base}, {"1.rb", one}, {"2.rb", two}}),
           "h.rb:Helpers::ok -calls[resolved]-> b.rb:Base::status");
}

TEST(RubyMethods, AnIncluderWithoutTheMethodLeavesACandidate) {
    expect(edges({{"h.rb", kHelpers},
                  {"p.rb", kPage},
                  {"e.rb", "class Empty\n  include Helpers\nend\n"}}),
           "h.rb:Helpers::ok -calls_candidate[heuristic of 1]-> p.rb:Page::status");
}

// rack's Response::Helpers, included by Response around it and by Response::Raw.
TEST(RubyMethods, TheClassAroundAModuleIsNotItsSelf) {
    const std::string around = "class Response\n  def status\n  end\n  def only\n  end\n"
                               "  module Helpers\n    def ok\n      status\n    end\n"
                               "    def lone\n      only\n    end\n  end\n";
    const std::string raw = "  class Raw\n    include Helpers\n    def status\n    end\n  end\n";
    const auto both = edges({{"a.rb", around + "  include Helpers\n" + raw + "end\n"}});
    expect(both, "a.rb:Response::Helpers::ok -calls_candidate[heuristic of 2]-> "
                 "a.rb:Response::Raw::status");
    const auto only_raw = edges({{"a.rb", around + raw + "end\n"}});
    expect(only_raw, "a.rb:Response::Helpers::ok -calls[resolved]-> a.rb:Response::Raw::status");
    EXPECT_EQ(only_raw.find("Response::only"), std::string::npos) << only_raw;
}

TEST(RubyMethods, AModuleIncludedThroughAModuleHasTheLastIncluders) {
    const std::string more = "module More\n  include Helpers\nend\n";
    const std::string page = "class Page\n  include More\n  def status\n  end\nend\n";
    expect(edges({{"h.rb", kHelpers}, {"m.rb", more}, {"p.rb", page}}),
           "h.rb:Helpers::ok -calls[resolved]-> p.rb:Page::status");
}

TEST(RubyMethods, ModulesIncludingEachOtherEnd) {
    const auto found = edges({{"a.rb", "module A\n  include B\n  def x\n    y\n  end\nend\n"
                                       "module B\n  include A\nend\n"}});
    EXPECT_EQ(found.find("calls"), std::string::npos) << found;
}

TEST(RubyMethods, IncludersComingAndGoingLeaveNothingStale) {
    graph::CodeGraph g;
    test::load(g, {{"h.rb", kHelpers}, {"p.rb", kPage}});
    const Files all{{"h.rb", kHelpers}, {"p.rb", kPage}, {"r.rb", kRaw}};
    test::feed(g, "r.rb", kRaw);
    g.settle();
    EXPECT_EQ(test::reference_edges(g), edges(all));
    test::feed(g, "r.rb", "class Raw\n  include Helpers\nend\n");
    g.settle();
    EXPECT_EQ(test::reference_edges(g), edges({{"h.rb", kHelpers},
                                               {"p.rb", kPage},
                                               {"r.rb", "class Raw\n  include Helpers\nend\n"}}));
    g.remove("r.rb");
    g.settle();
    EXPECT_EQ(test::reference_edges(g), edges({{"h.rb", kHelpers}, {"p.rb", kPage}}));
}

/// `include` written where no class or module can be named for it.
Files unnamed_includers(const std::string& module) {
    const std::string block = "Class.new do\n    include " + module + "\n  end\n";
    return {{"a method's block", "class Maker\n  def make\n  " + block + "  end\nend\n"},
            {"a class body's block", "class Maker\n  let(:page) { " + block + "  }\nend\n"},
            {"a constant's block", "Maker = Builder.new do\n  include " + module + "\nend\n"},
            {"a script", "include " + module + "\n"},
            {"a spec", "describe \"it\" do\n  include " + module + "\nend\n"},
            {"a hook", "module Maker\n  def self.included(base)\n    base.include " + module +
                           "\n  end\nend\n"}};
}

TEST(RubyMethods, AnIncluderWithNoNameLeavesACandidate) {
    const std::string nested = "module Web\n" + kHelpers + "end\n";
    const std::string page = "class Page\n  include Web::Helpers\n  def status\n  end\nend\n";
    for (const auto& [where, text] : unnamed_includers("Helpers")) {
        const auto found = edges({{"h.rb", kHelpers}, {"p.rb", kPage}, {"u.rb", text}});
        SCOPED_TRACE(where);
        expect(found, "h.rb:Helpers::ok -calls_candidate[heuristic of 1]-> p.rb:Page::status");
        expect(found, "u.rb -references[name_unique]-> h.rb:Helpers");
        EXPECT_EQ(found.find("Maker"), std::string::npos) << found;
    }
    for (const auto& [where, text] : unnamed_includers("Web::Helpers")) {
        const auto found = edges({{"h.rb", nested}, {"p.rb", page}, {"u.rb", text}});
        SCOPED_TRACE("by its path, " + where);
        expect(found, "h.rb:Web::Helpers::ok -calls_candidate[heuristic of 1]-> p.rb:Page::status");
        expect(found, "u.rb -references[resolved]-> h.rb:Web::Helpers");
        EXPECT_EQ(found.find("Maker -extends"), std::string::npos) << found;
        EXPECT_EQ(found.find("make -extends"), std::string::npos) << found;
    }
}

TEST(RubyMethods, ANamedIncluderIsNamedWhereverItIsWritten) {
    for (const std::string page :
         {"Page = Class.new do\n  include Helpers\n  def status\n  end\nend\n",
          "class Page\n  if ENV[\"X\"]\n    include Helpers\n  end\n  def status\n  end\nend\n",
          "class Page\n  include Helpers unless ENV[\"X\"]\n  def status\n  end\nend\n"}) {
        const auto found = edges({{"h.rb", kHelpers}, {"p.rb", page}});
        expect(found, "p.rb:Page -extends[name_unique]-> h.rb:Helpers");
        expect(found, "h.rb:Helpers::ok -calls[resolved]-> p.rb:Page::status");
    }
}

TEST(RubyMethods, AnUnnamedIncluderComingAndGoingLeavesNothingStale) {
    for (const auto& [where, text] : unnamed_includers("Helpers")) {
        SCOPED_TRACE(where);
        graph::CodeGraph g;
        test::load(g, {{"h.rb", kHelpers}, {"p.rb", kPage}, {"u.rb", "x = 1\n"}});
        test::feed(g, "u.rb", text);
        g.settle();
        EXPECT_EQ(test::reference_edges(g),
                  edges({{"h.rb", kHelpers}, {"p.rb", kPage}, {"u.rb", text}}));
        test::feed(g, "u.rb", "x = 1\n");
        g.settle();
        EXPECT_EQ(test::reference_edges(g), edges({{"h.rb", kHelpers}, {"p.rb", kPage}}));
    }
}

TEST(RubyMethods, ACallOnAClassIsNoInstanceMethod) {
    const std::string lib = "class Request\n  def self.load\n  end\n"
                            "  class << self\n    def parse\n    end\n  end\n"
                            "  def priority\n  end\nend\n"
                            "module Utils\n  module_function\n  def escape\n  end\nend\n";
    const auto found = edges({{"l.rb", lib},
                              {"u.rb", "class User\n  def go\n    Request.load\n    Request.parse\n"
                                       "    Request.priority\n    Utils.escape\n  end\nend\n"}});
    expect(found, "u.rb:User::go -calls[resolved]-> l.rb:Request::load");
    expect(found, "u.rb:User::go -calls[resolved]-> l.rb:Request::parse");
    expect(found, "u.rb:User::go -calls_candidate[heuristic of 1]-> l.rb:Request::priority");
    expect(found, "u.rb:User::go -calls[resolved]-> l.rb:Utils::escape");
}

} // namespace
