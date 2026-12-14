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

TEST(RubyMethods, AnIncluderMayOverrideTheModulesOwn) {
    const std::string own = "module Helpers\n  def ok\n    status\n  end\n"
                            "  def status\n  end\nend\n";
    const std::string plain = "class Plain\n  include Helpers\nend\n";
    expect(edges({{"h.rb", own}, {"e.rb", plain}}),
           "h.rb:Helpers::ok -calls[resolved]-> h.rb:Helpers::status");
    const auto found = edges({{"h.rb", own}, {"p.rb", kPage}, {"e.rb", plain}});
    expect(found, "h.rb:Helpers::ok -calls_candidate[heuristic of 2]-> h.rb:Helpers::status");
    expect(found, "h.rb:Helpers::ok -calls_candidate[heuristic of 2]-> p.rb:Page::status");
    expect(edges({{"h.rb", own},
                  {"m.rb", "module More\n  include Helpers\nend\n"},
                  {"p.rb", "class Page\n  include More\n  def status\n  end\nend\n"}}),
           "h.rb:Helpers::ok -calls_candidate[heuristic of 2]-> p.rb:Page::status");
    graph::CodeGraph g;
    test::load(g, {{"h.rb", own}, {"p.rb", "class Page\n  include Helpers\nend\n"}});
    test::feed(g, "p.rb", kPage);
    g.settle();
    EXPECT_EQ(test::reference_edges(g), edges({{"h.rb", own}, {"p.rb", kPage}}));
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

TEST(RubyMethods, TwoModulesOfOneClassMayBothHaveTheMethod) {
    const std::string a = "module A\n  def run\n    status\n  end\n  def status\n  end\nend\n";
    const std::string b = "module B\n  def status\n  end\nend\n";
    const std::string base = "class Base\n  def status\n  end\nend\n";
    const auto found =
        edges({{"a.rb", a}, {"b.rb", b}, {"c.rb", "class C\n  include A\n  include B\nend\n"}});
    expect(found, "a.rb:A::run -calls_candidate[heuristic of 2]-> a.rb:A::status");
    expect(found, "a.rb:A::run -calls_candidate[heuristic of 2]-> b.rb:B::status");
    // A module stands before the superclass.
    const auto under = edges({{"a.rb", a},
                              {"d.rb", base},
                              {"c.rb", "class C < Base\n  include A\n  def go\n    status\n"
                                       "  end\nend\n"}});
    expect(under, "a.rb:A::run -calls[resolved]-> a.rb:A::status");
    expect(under, "c.rb:C::go -calls[resolved]-> a.rb:A::status");
}

/// Four layers of modules, each including every one of the layer before.
std::string layered_modules(int wide) {
    std::string out = "module L0M0\n  def run\n    missing\n  end\nend\n";
    for (int at = wide; at < 5 * wide; ++at) {
        const int layer = at / wide;
        out += "module L";
        out += std::to_string(layer) + "M" + std::to_string(at % wide) + "\n";
        for (int of = 0; of < (layer == 1 ? 1 : wide); ++of) {
            out += "  include L";
            out += std::to_string(layer - 1) + "M" + std::to_string(of) + "\n";
        }
        out += "end\n";
    }
    return out;
}

TEST(RubyMethods, EachModuleIsAskedOnce) {
    const auto examined = [](const std::string& call) {
        auto text = layered_modules(16);
        text.replace(text.find("missing"), 7, call);
        graph::CodeGraph g;
        test::load(g, {{"a.rb", text + "module Odd\n  def missing\n  end\nend\n"}});
        return g.resolver().stats().candidates_examined;
    };
    // 64 modules with 16 bases each, not 16 to the fourth ways down to the last.
    EXPECT_LT(examined("missing") - examined("1"), 20'000U);
}

// Each layer includes both modules of the one before: a billion ways down.
TEST(RubyMethods, OneMethodIsOneAnswerHoweverManyWaysLeadToIt) {
    std::string text = "module M0A\n  def shared\n  end\nend\nmodule M0B\n  include M0A\nend\n";
    for (int at = 1; at <= 30; ++at) {
        const auto before = std::to_string(at - 1);
        for (const char* side : {"A", "B"}) {
            text += "module M" + std::to_string(at) + side + "\n  include M" + before +
                    "A\n  include M" + before + "B\nend\n";
        }
    }
    expect(edges({{"a.rb", text + "class C\n  include M30A\n  include M30B\n  def go\n"
                                  "    shared\n  end\nend\n"}}),
           "a.rb:C::go -calls[resolved]-> a.rb:M0A::shared");
}

TEST(RubyMethods, AnUnknownModuleMayStandBeforeTheSuperclass) {
    const auto found = [](const std::string& include) {
        return edges(
            {{"b.rb", "class Base\n  def status\n  end\nend\n"},
             {"c.rb", "class C < Base\n" + include + "  def go\n    status\n  end\nend\n"}});
    };
    expect(found(""), "c.rb:C::go -calls[resolved]-> b.rb:Base::status");
    expect(found("  include External\n"),
           "c.rb:C::go -calls_candidate[heuristic of 1]-> b.rb:Base::status");
}

TEST(RubyMethods, AModuleAnswersToWhatItExposes) {
    const std::string certain = "u.rb:go -calls[resolved]-> l.rb:Utils::escape";
    const std::string candidate = "u.rb:go -calls_candidate[heuristic of 1]-> l.rb:Utils::escape";
    const auto found = [](const std::string& body) {
        return edges({{"l.rb", "module Utils\n  " + body + "\nend\n"},
                      {"u.rb", "def go\n  Utils.escape\nend\n"}});
    };
    for (const std::string body :
         {"module_function\n  def escape; end", "module_function; def other; end; def escape; end",
          "def escape; end\n  module_function :escape",
          "def escape; end\n  module_function 'escape'", "module_function def escape; end",
          "extend self\n  def escape; end", "def escape; end\n  extend self",
          "def self.escape; end"}) {
        SCOPED_TRACE(body);
        expect(found(body), certain);
    }
    for (const std::string body :
         {"def escape; end", "def escape; end\n  module_function",
          "extend Other\n  def escape; end", "module_function\n  public\n  def escape; end",
          "module_function :escape\n  def escape; end",
          "module_function :other\n  def escape; end"}) {
        SCOPED_TRACE(body);
        expect(found(body), candidate);
    }
    graph::CodeGraph g;
    const std::string use = "def go\n  Utils.escape\nend\n";
    test::load(g, {{"l.rb", "module Utils\n  def escape; end\nend\n"}, {"u.rb", use}});
    test::feed(g, "l.rb", "module Utils\n  extend self\n  def escape; end\nend\n");
    g.settle();
    expect(test::reference_edges(g), certain);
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
