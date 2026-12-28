// Which method a bare Ruby call, or a call on a class, is (ruby_methods.cpp).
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

TEST(RubyMethods, AQualifiedRackConstructorDoesNotGuessAnExtendedFactorysResult) {
    const std::string use = "require_relative 'request'\n"
                            "def exercise(app)\n  Rack::MockRequest.new(app).get('/')\nend\n";
    const std::string request = "module Rack\n  class MockRequest\n"
                                "    def get(uri)\n    end\n";
    const std::string twin = "class MockRequest\n  def get(uri); end\nend\n";
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"request.rb", request + "  end\nend\n"}, {"twin.rb", twin}, {"use.rb", use}});
    const auto direct = test::reference_edges(g);
    expect(direct, "use.rb:exercise -calls[resolved]-> request.rb:Rack::MockRequest::get");
    EXPECT_EQ(direct.find("-> twin.rb:MockRequest::get"), std::string::npos) << direct;
    const std::string factory = "module Factory\n  def new(app); app; end\nend\n";
    test::feed(g, "request.rb", factory + request + "    extend Factory\n  end\nend\n");
    g.settle();
    const auto extended = test::reference_edges(g);
    EXPECT_EQ(extended.find("use.rb:exercise -calls[resolved]-> request.rb:Rack::MockRequest::get"),
              std::string::npos)
        << extended;
    EXPECT_EQ(extended.find("use.rb:exercise -calls[resolved]-> twin.rb:MockRequest::get"),
              std::string::npos)
        << extended;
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
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
        graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
        graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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

// `extend Factory` gives the class Factory's `new`: what `C.new` makes is
// Factory's to say, never surely an instance of C. In one file or across files.
TEST(RubyMethods, AnExtendedModulesNewIsTheClasses) {
    const std::string lib = "class Other\n  def hit\n  end\nend\n"
                            "module Factory\n  def new\n    Other.new\n  end\nend\n";
    const auto sure_of_c = [](const std::string& found) {
        for (std::size_t at = 0; at < found.size();) {
            const auto end = found.find('\n', at);
            const auto line = found.substr(at, end - at);
            at = end + 1;
            if (line.find("go -calls[") != std::string::npos && line.ends_with("C::hit")) {
                return true;
            }
        }
        return false;
    };
    const std::string use = "def go\n  C.new.hit\nend\n";
    for (const std::string c :
         {"class C\n  extend Factory\n  def hit\n  end\nend\n",
          "class C\n  class << self\n    include Factory\n  end\n  def hit\n  end\nend\n",
          "class Base\n  extend Factory\nend\nclass C < Base\n  def hit\n  end\nend\n"}) {
        SCOPED_TRACE(c);
        for (const auto& files :
             {Files{{"a.rb", lib + c + use}}, Files{{"l.rb", lib}, {"c.rb", c}, {"u.rb", use}},
              Files{{"l.rb", lib}, {"c.rb", c + use}}}) {
            EXPECT_FALSE(sure_of_c(edges(files))) << edges(files);
        }
    }
    // A call that hands over no module leaves the class's own `new`, as does a
    // gem's module (none here has its name: assumed to have no `new`); and an
    // `extend` that comes or goes later reaches the caller.
    const std::string plain = "class C\n  validate :x\n  def hit\n  end\nend\n";
    const std::string gem = "class C\n  extend Forwardable\n  def hit\n  end\nend\n";
    for (const auto& c : {plain, gem}) {
        EXPECT_TRUE(sure_of_c(edges({{"l.rb", lib}, {"c.rb", c + use}}))) << c;
        EXPECT_TRUE(sure_of_c(edges({{"l.rb", lib}, {"c.rb", c}, {"u.rb", use}}))) << c;
    }
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"l.rb", lib}, {"c.rb", plain}, {"u.rb", use}});
    test::feed(g, "c.rb", "class C\n  extend Factory\n  def hit\n  end\nend\n");
    g.settle();
    EXPECT_FALSE(sure_of_c(test::reference_edges(g))) << test::reference_edges(g);
    test::feed(g, "c.rb", plain);
    g.settle();
    EXPECT_TRUE(sure_of_c(test::reference_edges(g))) << test::reference_edges(g);
}

// Ruby's `nil` has methods (`to_s`, `inspect`, any a gem adds to NilClass):
// a value that may be nil sends to NilClass or to the class; `&.` never to nil.
TEST(RubyMethods, AValueThatMayBeNilMayCallNilsMethod) {
    const auto found =
        edges({{"shelf.rb", "class Shelf\n  def to_s\n    ''\n  end\n  def hit\n  end\nend\n"},
               {"u.rb", "def plain(flag)\n  x = (Shelf.new if flag)\n  x.to_s\nend\n"
                        "def safe(flag)\n  x = (Shelf.new if flag)\n  x&.to_s\nend\n"
                        "def own(flag)\n  x = (Shelf.new if flag)\n  x.hit\nend\n"}});
    EXPECT_EQ(found.find("u.rb:plain -calls["), std::string::npos) << found;
    EXPECT_EQ(found.find("u.rb:own -calls["), std::string::npos) << found;
    expect(found, "u.rb:safe -calls[name_unique]-> shelf.rb:Shelf::to_s");
    // Across files too: what a method that may give nil returns.
    const auto across =
        edges({{"shelf.rb", "class Shelf\n  def to_s\n    ''\n  end\nend\n"},
               {"repo.rb", "class Repo\n  def find(flag)\n    Shelf.new if flag\n  end\nend\n"},
               {"u.rb", "def plain(r)\n  Repo.new.find(1).to_s\nend\n"
                        "def safe(r)\n  Repo.new.find(1)&.to_s\nend\n"}});
    EXPECT_EQ(across.find("u.rb:plain -calls[name_unique]-> shelf"), std::string::npos) << across;
    EXPECT_EQ(across.find("u.rb:plain -calls[resolved]-> shelf"), std::string::npos) << across;
}

// `extend Counted` gives the class itself Counted's methods: a bare call in a
// `def self.f` reaches them, one in an instance method does not.
TEST(RubyMethods, AnExtendedModulesMethodsAreTheClasssOwn) {
    const auto found =
        edges({{"m.rb", "module Counted\n  def tally\n  end\nend\n"},
               {"c.rb", "class C\n  extend Counted\n  def self.open\n    tally\n  end\n"
                        "  def ring\n    tally\n  end\nend\n"}});
    expect(found, "c.rb:C::open -calls[resolved]-> m.rb:Counted::tally");
    EXPECT_EQ(found.find("c.rb:C::ring -calls["), std::string::npos) << found;
}

// `extend` copies no `def self.tally`; `module_function` would, and the facts
// tell the two apart no more than `include` does: a candidate, never certain.
TEST(RubyMethods, AnExtendedModulesSingletonMethodIsNoCertainAnswer) {
    for (const std::string own :
         {"  def self.tally\n  end\n", "  module_function\n  def tally\n  end\n"}) {
        SCOPED_TRACE(own);
        const auto found = edges(
            {{"m.rb", "module Counted\n" + own + "end\n"},
             {"c.rb", "class C\n  extend Counted\n  def self.open\n    tally\n  end\nend\n"}});
        EXPECT_EQ(found.find("c.rb:C::open -calls[resolved]"), std::string::npos) << found;
        expect(found, "c.rb:C::open -calls_candidate[heuristic of 1]-> m.rb:Counted::tally");
    }
}

// `Other.extend M` in C's body extends Other, not C. `self.extend M` is C's own,
// however `self` is spelled.
TEST(RubyMethods, AnExtendOnAnotherReceiverIsNoExtendOfTheClass) {
    const auto with = [](const std::string& extend) {
        return edges(
            {{"m.rb", "module Counted\n  def tally\n  end\nend\n"},
             {"c.rb", "class C\n  " + extend + "\n  def self.open\n    tally\n  end\nend\n"}});
    };
    for (const std::string extend :
         {"Other.extend Counted", "other.extend(Counted)", "Other::Deep.extend Counted",
          "selfish.extend Counted", "Other.extend Counted if true"}) {
        SCOPED_TRACE(extend);
        const auto found = with(extend);
        EXPECT_EQ(found.find("c.rb:C::open -calls[resolved]"), std::string::npos) << found;
    }
    for (const std::string extend :
         {"self.extend Counted", "self.extend(Counted)", "(self).extend Counted",
          "( # why\n    self ).extend Counted"}) {
        SCOPED_TRACE(extend);
        expect(with(extend), "c.rb:C::open -calls[resolved]-> m.rb:Counted::tally");
    }
    const auto guarded = with("self.extend Counted if ENV['X']");
    EXPECT_EQ(guarded.find("c.rb:C::open -calls[resolved]"), std::string::npos) << guarded;
    expect(guarded, "c.rb:C::open -calls_candidate[heuristic of 1]-> m.rb:Counted::tally");
}

// An `extend` the body may not run gives the class those methods or not: what it
// answers is a candidate, never certain.
TEST(RubyMethods, AnExtendUnderAConditionGivesCandidates) {
    for (const std::string extend :
         {"extend Counted if false", "extend Counted unless ENV['X']",
          "if ENV['X']\n    extend Counted\n  end", "[1].each { extend Counted }"}) {
        SCOPED_TRACE(extend);
        const auto found = edges(
            {{"m.rb", "module Counted\n  def tally\n  end\nend\n"},
             {"c.rb", "class C\n  " + extend + "\n  def self.open\n    tally\n  end\nend\n"}});
        EXPECT_EQ(found.find("c.rb:C::open -calls[resolved]"), std::string::npos) << found;
        expect(found, "c.rb:C::open -calls_candidate[heuristic of 1]-> m.rb:Counted::tally");
    }
}

// `class << self; extend M; end` gives M's methods to the singleton class's own
// singleton class, not to C: `C.tally` is none of them. `include` there is C's.
TEST(RubyMethods, AnExtendInTheSingletonClassIsNotTheClasss) {
    const auto with = [](const std::string& body) {
        return edges({{"m.rb", "module Counted\n  def tally\n  end\nend\n"},
                      {"c.rb", "class C\n  class << self\n    " + body +
                                   "\n  end\n  def self.run\n    tally\n  end\nend\n"}});
    };
    for (const std::string extend :
         {"extend Counted", "extend Counted if false", "[1].each { extend Counted }"}) {
        SCOPED_TRACE(extend);
        const auto found = with(extend);
        EXPECT_EQ(found.find("c.rb:C::run -calls"), std::string::npos) << found;
    }
    expect(with("include Counted"), "c.rb:C::run -calls[resolved]-> m.rb:Counted::tally");
}

// Each class's `extend`s are found once per file, not by reading every
// inheritance of the file for each class asked about.
TEST(RubyMethods, EachClassReadsItsOwnExtendsAlone) {
    const auto examined = [](int classes) {
        std::string text;
        for (int i = 0; i < classes; ++i) {
            const auto c = "C" + std::to_string(i);
            text += "class " + c + "\n  extend Forwardable\n  def self.open\n    tally\n  end\n" +
                    "  def hit\n  end\nend\ndef go" + std::to_string(i) + "\n  " + c +
                    ".new.hit\nend\n";
        }
        graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{"a.rb", text}});
        return g.resolver().stats().candidates_examined;
    };
    // Linear in the classes: twice as many cost about twice as much, not four times.
    const auto small = examined(100);
    const auto large = examined(200);
    EXPECT_LT(large, small * 3) << small << " then " << large;
}

} // namespace
