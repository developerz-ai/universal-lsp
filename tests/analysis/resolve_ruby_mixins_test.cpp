// The order Ruby looks a method up in: what a class prepends, the class, what it includes
// (the last first), then its superclass; `super` goes on from the class or module the
// method is written in (resolve/ruby_methods.cpp).
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class RubyMixins : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(RubyMixins, AreAskedInRubysOrder) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// Modules A, B and P and a class Base that all have `status`, and class C of `body`.
std::map<std::string, std::string> project(const std::string& body,
                                           const std::string& head = "class C < Base") {
    const auto with = [](const std::string& kind, const std::string& name) {
        return kind + " " + name + "\n  def status\n  end\nend\n";
    };
    return {{"a.rb", with("module", "A")},
            {"b.rb", with("module", "B")},
            {"p.rb", with("module", "P")},
            {"base.rb", with("class", "Base")},
            {"c.rb", head + "\n" + body + "  def go\n    status\n  end\nend\n"}};
}

EdgeCase go(const char* what, const std::string& body, const std::string& to,
            const std::string& expected) {
    return {what, project(body), "c.rb:C::go", to, expected};
}

const std::string kOwn = "  def status\n  end\n";

INSTANTIATE_TEST_SUITE_P(
    Order, RubyMixins,
    ::testing::Values(
        go("the superclass's, alone", "", "base.rb:Base::status", "certain"),
        go("a module before the superclass", "  include A\n", "a.rb:A::status", "certain"),
        go("the superclass's is not one then", "  include A\n", "base.rb:Base::status", "none"),
        go("the last module included first", "  include A\n  include B\n", "b.rb:B::status",
           "certain"),
        go("never the one before it", "  include A\n  include B\n", "a.rb:A::status", "none"),
        go("of one include, the first named", "  include A, B\n", "a.rb:A::status", "certain"),
        go("of one include, never the next", "  include A, B\n", "b.rb:B::status", "none"),
        go("an include again moves nothing", "  include A\n  include B\n  include A\n",
           "b.rb:B::status", "certain"),
        go("the class before a module", "  include A\n" + kOwn, "c.rb:C::status", "certain"),
        go("what is prepended before the class", "  prepend P\n" + kOwn, "p.rb:P::status",
           "certain"),
        go("the class's own is not one then", "  prepend P\n" + kOwn, "c.rb:C::status", "none"),
        go("prepended before included, in any order", "  prepend P\n  include A\n",
           "p.rb:P::status", "certain"),
        go("one that may not be prepended is a guess", "  prepend P if ENV['P']\n" + kOwn,
           "c.rb:C::status", "candidate"),
        go("and so is the module", "  prepend P if ENV['P']\n" + kOwn, "p.rb:P::status",
           "candidate"),
        go("one of a gem may have it", "  prepend Gem::Thing\n" + kOwn, "c.rb:C::status",
           "candidate")));

INSTANTIATE_TEST_SUITE_P(
    Ancestors, RubyMixins,
    ::testing::Values(
        // Base has A already: C's `include A` adds nothing, and B stands before both.
        EdgeCase{"a module the superclass has stays where it is",
                 {{"a.rb", "module A\n  def status\n  end\nend\n"},
                  {"b.rb", "module B\n  def status\n  end\nend\n"},
                  {"base.rb", "class Base\n  include A\nend\n"},
                  {"c.rb", "class C < Base\n  include B\n  include A\n  def go\n    status\n"
                           "  end\nend\n"}},
                 "c.rb:C::go",
                 "a.rb:A::status",
                 "none"},
        EdgeCase{"what an included module includes comes after it",
                 {{"a.rb", "module A\n  def status\n  end\nend\n"},
                  {"b.rb", "module B\n  include A\n  def status\n  end\nend\n"},
                  {"c.rb", "class C\n  include B\n  def go\n    status\n  end\nend\n"}},
                 "c.rb:C::go",
                 "b.rb:B::status",
                 "certain"},
        EdgeCase{"what a module prepends comes before it",
                 {{"p.rb", "module P\n  def status\n  end\nend\n"},
                  {"b.rb", "module B\n  prepend P\n  def status\n  end\nend\n"},
                  {"c.rb", "class C\n  include B\n  def go\n    status\n  end\nend\n"}},
                 "c.rb:C::go",
                 "p.rb:P::status",
                 "certain"},
        EdgeCase{"on a value too",
                 {{"p.rb", "module P\n  def status\n  end\nend\n"},
                  {"c.rb", "class C\n  prepend P\n  def status\n  end\nend\n"},
                  {"u.rb", "def run\n  C.new.status\nend\n"}},
                 "u.rb:run",
                 "p.rb:P::status",
                 "certain"},
        EdgeCase{"the last module extended first",
                 {{"a.rb", "module A\n  def status\n  end\nend\n"},
                  {"b.rb", "module B\n  def status\n  end\nend\n"},
                  {"c.rb", "class C\n  extend A\n  extend B\n  def self.go\n    status\n"
                           "  end\nend\n"}},
                 "c.rb:C::go",
                 "b.rb:B::status",
                 "certain"},
        EdgeCase{"never the one extended before it",
                 {{"a.rb", "module A\n  def status\n  end\nend\n"},
                  {"b.rb", "module B\n  def status\n  end\nend\n"},
                  {"c.rb", "class C\n  extend A\n  extend B\n  def self.go\n    status\n"
                           "  end\nend\n"}},
                 "c.rb:C::go",
                 "a.rb:A::status",
                 "none"}));

/// Class C < Base (which includes Deep) includes A; `written` is where `super` is.
EdgeCase super_of(const char* what, const std::string& c, const std::string& from,
                  const std::string& to, const std::string& expected) {
    return {what,
            {{"a.rb", "module A\n  def save\n    super\n  end\nend\n"},
             {"base.rb", "class Base\n  def save(now)\n  end\n  def self.open\n  end\nend\n"},
             {"c.rb", c}},
            from,
            to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Super, RubyMixins,
    ::testing::Values(
        super_of("calls the superclass's method of its name",
                 "class C < Base\n  def save(now)\n    super\n  end\nend\n", "c.rb:C::save",
                 "base.rb:Base::save", "certain"),
        super_of("with arguments", "class C < Base\n  def save(now)\n    super(1)\n  end\nend\n",
                 "c.rb:C::save", "base.rb:Base::save", "certain"),
        super_of("a module included comes first",
                 "class C < Base\n  include A\n  def save(now)\n    super\n  end\nend\n",
                 "c.rb:C::save", "a.rb:A::save", "certain"),
        super_of("never the superclass's then",
                 "class C < Base\n  include A\n  def save(now)\n    super\n  end\nend\n",
                 "c.rb:C::save", "base.rb:Base::save", "none"),
        super_of("a class method's is the superclass's class method",
                 "class C < Base\n  def self.open\n    super\n  end\nend\n", "c.rb:C::open",
                 "base.rb:Base::open", "certain"),
        super_of("in a block, still the method's",
                 "class C < Base\n  def save(now)\n    [1].each { super }\n  end\nend\n",
                 "c.rb:C::save", "base.rb:Base::save", "certain"),
        super_of("no ancestor here has it",
                 "class C < Gem\n  def save(now)\n    super\n  end\nend\n", "c.rb:C::save",
                 "base.rb:Base::save", "none"),
        super_of("a module's is what comes after it in its only includer",
                 "class C < Base\n  include A\nend\n", "a.rb:A::save", "base.rb:Base::save",
                 "certain"),
        super_of("of two includers, one with none: a guess",
                 "class C < Base\n  include A\nend\nclass D\n  include A\nend\n", "a.rb:A::save",
                 "base.rb:Base::save", "candidate"),
        super_of("in a class with no name, no one's",
                 "class C < Base\n  def make\n    Class.new do\n      def save(now)\n"
                 "        super\n      end\n    end\n  end\nend\n",
                 "c.rb:C::save", "base.rb:Base::save", "none")));

/// C#go calls `status`, which C has and Base has not where `own`, else the other way round;
/// `patch` is another file.
EdgeCase reopened(const char* what, bool own, const std::string& patch, const std::string& to,
                  const std::string& expected) {
    const std::string status = "  def status\n  end\n";
    return {what,
            {{"a.rb", "module A\n" + status + "end\n"},
             {"base.rb", "class Base\n" + (own ? std::string{} : status) + "end\n"},
             {"c.rb", "class C < Base\n" + (own ? status : std::string{}) +
                          "  def go\n    status\n  end\nend\n"},
             {"patch.rb", patch}},
            "c.rb:C::go",
            to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    AClassOpenedAgain, RubyMixins,
    ::testing::Values(
        reopened("prepends a module", true, "class C\n  prepend A\nend\n", "a.rb:A::status",
                 "candidate"),
        reopened("so its own is no certain answer", true, "class C\n  prepend A\nend\n",
                 "c.rb:C::status", "candidate"),
        reopened("prepend called on it", true, "C.prepend(A)\n", "a.rb:A::status", "candidate"),
        reopened("prepend sent to it", true, "C.send(:prepend, A)\n", "c.rb:C::status",
                 "candidate"),
        reopened("includes a module", false, "class C\n  include A\nend\n", "a.rb:A::status",
                 "candidate"),
        reopened("so the superclass's is no certain answer", false, "class C\n  include A\nend\n",
                 "base.rb:Base::status", "candidate"),
        reopened("include called on it", false, "C.include(A)\n", "a.rb:A::status", "candidate"),
        reopened("include sent to it", false, "C.send(:include, A)\n", "base.rb:Base::status",
                 "candidate"),
        reopened("its own comes before a module it includes", true, "C.include(A)\n",
                 "c.rb:C::status", "certain"),
        reopened("another class's mixin is not its", true,
                 "module Other\n  class C\n    prepend A\n  end\nend\n", "c.rb:C::status",
                 "certain"),
        reopened("nor one called on another", true, "Other::C.prepend(A)\n", "c.rb:C::status",
                 "certain"),
        reopened("a method of its own where the superclass has one too", false,
                 "class C\n  def status\n  end\nend\n", "base.rb:Base::status", "candidate"),
        reopened("another class there changes nothing", true, "class Late\nend\n", "c.rb:C::status",
                 "certain"),
        EdgeCase{"prepends in the same file",
                 {{"a.rb", "module A\n  def status\n    super\n  end\nend\n"},
                  {"c.rb", "class C\n  def status\n  end\n  def go\n    status\n  end\nend\n"
                           "class C\n  prepend A\nend\n"}},
                 "c.rb:C::go",
                 "a.rb:A::status",
                 "certain"},
        EdgeCase{"and the module's super is the class's",
                 {{"a.rb", "module A\n  def status\n    super\n  end\nend\n"},
                  {"c.rb", "class C\n  def status\n  end\nend\nclass C\n  prepend A\nend\n"}},
                 "a.rb:A::status",
                 "c.rb:C::status",
                 "certain"},
        EdgeCase{"prepends in its singleton class",
                 {{"a.rb", "module A\n  def open\n  end\nend\n"},
                  {"c.rb", "class C\n  class << self\n    prepend A\n  end\n"
                           "  def self.open\n  end\nend\n"},
                  {"u.rb", "def go\n  C.open\nend\n"}},
                 "u.rb:go",
                 "a.rb:A::open",
                 "certain"},
        EdgeCase{"an instance's method is no class method where that module has none",
                 {{"a.rb", "module A\nend\n"},
                  {"c.rb", "class C\n  class << self\n    prepend A\n  end\n"
                           "  def open\n  end\nend\n"},
                  {"u.rb", "def go\n  C.open\nend\n"}},
                 "u.rb:go",
                 "c.rb:C::open",
                 "candidate"},
        EdgeCase{"extended from outside, before what the superclass has",
                 {{"a.rb", "module A\n  def open\n  end\nend\n"},
                  {"c.rb", "class Base\n  def self.open\n  end\nend\nclass C < Base\nend\n"},
                  {"patch.rb", "C.extend(A)\n"},
                  {"u.rb", "def go\n  C.open\nend\n"}},
                 "u.rb:go",
                 "a.rb:A::open",
                 "candidate"},
        EdgeCase{"so the superclass's is no certain answer",
                 {{"a.rb", "module A\n  def open\n  end\nend\n"},
                  {"c.rb", "class Base\n  def self.open\n  end\nend\nclass C < Base\nend\n"},
                  {"patch.rb", "class Other\n  C.extend(A)\nend\n"},
                  {"u.rb", "def go\n  C.open\nend\n"}},
                 "u.rb:go",
                 "c.rb:Base::open",
                 "candidate"},
        // Pinned (docs/analysis/known-limits.md): which file is loaded last, nothing here says.
        reopened("defines the method again: its own file's is taken for the one", true,
                 "class C\n  def status\n  end\nend\n", "c.rb:C::status", "certain"),
        EdgeCase{"a module of a namespace, mixed in from outside",
                 {{"a.rb", "module Web\n  module A\n    def status\n    end\n  end\nend\n"},
                  {"c.rb", "class C\n  def status\n  end\n  def go\n    status\n  end\nend\n"},
                  {"patch.rb", "C.prepend(Web::A)\n"}},
                 "c.rb:C::go",
                 "a.rb:Web::A::status",
                 "candidate"},
        EdgeCase{"never its own class method then",
                 {{"a.rb", "module A\n  def open\n  end\nend\n"},
                  {"c.rb", "class C\n  class << self\n    prepend A\n  end\n"
                           "  def self.open\n  end\nend\n"},
                  {"u.rb", "def go\n  C.open\nend\n"}},
                 "u.rb:go",
                 "c.rb:C::open",
                 "none"}));

// The answer moves when only the other file's mixins do.
TEST(RubyAncestors, AMixinComingAndGoingElsewhereLeavesNothingStale) {
    const std::string own = "c.rb:C::go -calls[resolved]-> c.rb:C::status";
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.rb", "module A\n  def status\n  end\nend\n"},
                   {"c.rb", "class C\n  def status\n  end\n  def go\n    status\n  end\nend\n"},
                   {"patch.rb", "class C\nend\n"}});
    const auto certain = [&] { return test::reference_edges(g).find(own) != std::string::npos; };
    EXPECT_TRUE(certain());
    for (const std::string mixin : {"class C\n  prepend A\nend\n", "C.prepend(A)\n"}) {
        SCOPED_TRACE(mixin);
        test::feed(g, "patch.rb", mixin);
        g.settle();
        EXPECT_FALSE(certain());
        test::feed(g, "patch.rb", "class C\nend\n");
        g.settle();
        EXPECT_TRUE(certain());
    }
    test::feed(g, "patch.rb", "C.prepend(A)\n");
    g.settle();
    EXPECT_FALSE(certain());
    g.remove("patch.rb");
    g.settle();
    EXPECT_TRUE(certain());
}

// Superclasses of superclasses, and modules that include each other: neither runs away.
TEST(RubyAncestors, ALongChainAndACycleEnd) {
    std::string chain = "class C0\n  def status\n  end\nend\n";
    for (int i = 1; i <= 3000; ++i) {
        chain += "class C" + std::to_string(i) + " < C" + std::to_string(i - 1) + "\nend\n";
    }
    const EdgeCase deep{
        "",
        {{"a.rb", chain + "class Last < C3000\n  def go\n    status\n  end\nend\n"}},
        "a.rb:Last::go",
        "a.rb:C0::status",
        ""};
    EXPECT_NE(test::edge(deep), "certain") << "past what is asked: not known to be there";
    const EdgeCase cycle{"",
                         {{"a.rb", "class A < B\n  def go\n    super\n  end\nend\n"
                                   "class B < A\n  prepend M\nend\n"
                                   "module M\n  include N\nend\nmodule N\n  include M\nend\n"}},
                         "a.rb:A::go",
                         "a.rb:A::go",
                         ""};
    EXPECT_NE(test::edge(cycle), "certain");
}

} // namespace
